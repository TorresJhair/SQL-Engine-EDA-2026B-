# Plan de ejecución — Trabajo Final (revisado)

**Motor de Ejecución SQL en Disco y Servidor Concurrente**

Fecha de entrega: **miércoles 9/dic** · Exposición: **viernes 11/dic**
Base verificada: el proyecto compila y **24/24 suites de CTest en verde**.
Revisión de cumplimiento: **28/nov**, contrastada contra `EDA_Trab_Final.md`.

---

## 0. Auditoría de cumplimiento

Esta sección documenta los hallazgos de la verificación profunda del plan contra el
enunciado. Cada hallazgo está corregido en las fases correspondientes.

### 0.1 Hallazgos críticos corregidos

| # | Hallazgo | Impacto | Corrección | Fase |
|---|---|---|---|---|
| 1 | El módulo semántico vive en `src/semantic`, pero el enunciado exige `/semantic_analyzer` | No cumple §4.1.1 | Renombrar a `src/semantic_analyzer` y actualizar includes/CMake/docs | B |
| 2 | El pipeline del compilador está dentro de `semantic_cli.cpp` (imprime y retorna) | El servidor no puede reutilizarlo | Extraer `compileSelect()` sin I/O ni `exit` | E |
| 3 | `phase1_core` contendría `std::thread` sin enlazar `Threads::Threads` | Fallo de enlace en `tests`, `semantic`, etc. | Librería `phase2_core` con `Threads::Threads` **PUBLIC** | CMake |
| 4 | `BTree::open` crea un árbol vacío si el índice falta o está vacío | `WHERE clave = X` devolvería 0 filas | Validar `size() > 0` y si no, fallback a `Scan` | E |
| 5 | `Catalog`/`Table::find` son case-sensitive | `SELECT Nombre FROM Estudiantes` falla | Normalizar identificadores a minúsculas al cargar y buscar | B |
| 6 | El AST guarda solo `lexeme`; no hay valor parseado | El evaluador no puede comparar sin parsear | Parsear literales en el evaluador (`int64`, `strtod`, cadena ya sin comillas) | E |
| 7 | `Tuple::at` usa `assert` + `operator[]` | Esquema desalineado lee fuera de rango en Release | Validar `fieldCount()` contra el catálogo antes de proyectar | E |
| 8 | Seeder y servidor podrían usar `page_size` distinto | `PageManager::open` devuelve `Corrupt` | `--page-size` consistente + manifiesto `data/manifest.txt` | D/F |
| 9 | Re-ejecutar el seeder duplica datos y rompe `bulkLoad` | Datos inconsistentes | `--reset` (borra `data/` e `index/`) y directorios creados | D |
| 10 | Protocolo sin categoría de error ni metadatos | No cumple §3.3 ni §4.1.4 | Trama con `status` (LEX/SINT/SEM/EJEC) y respuesta con filas+tiempo | F |

### 0.2 Trazabilidad `EDA_Trab_Final.md` → plan

| Requisito del enunciado | Fase | Evidencia |
|---|---|---|
| §3.1 catálogo con archivo físico, ordinal y tipo | B | `Table.heap_path/index_path/key_ordinal`, `Column.ordinal/type` |
| §3.1 SeqScan con cursor propio por hilo | E | `StorageEngine` con `PageManager`/`HeapFile` por hilo |
| §3.1 acceso indexado exacto (opcional) | D/E | `BTree` sobre PK INT; fallback a scan |
| §3.1 concurrencia de lectura segura | E/F | instancias por hilo, catálogo inmutable |
| §3.1 deserializar INT/FLOAT/VARCHAR/BOOLEAN | A/E | `Value` tags 0–3 + `Scalar` |
| §3.2 WHERE en postorden (relacionales y lógicos) | E | `ExpressionEvaluator` |
| §3.2 proyección con `*` ya expandido | E | `ProjItem.ordinal` |
| §3.3 `db_server`/`db_client` TCP independientes | F | ejecutables + protocolo |
| §3.3 protocolo OK/ERROR y lectura fragmentada | F | `[status][len BE][payload]` con bucle de lectura |
| §4 `StorageEngine/TableScanner` | E | `storage_engine.*` |
| §4 `ExpressionEvaluator` stateless con promoción | E | `evaluator.*` |
| §4 `QueryExecutor` que mide ms | E | `executor.*` |
| §4 `TCPServer`/`TCPClient` | F | `network/*` |
| §4.1.1 integrar `/lexer /parser_ll1 /semantic_analyzer /execution_engine /network` | B/E/F | B renombra; E/F crean las otras dos |
| §4.1.2 ≥1000 registros por tabla | D | `db_seed --rows 1000` |
| §4.1.3 ≥5 clientes simultáneos | F/G | `test_server` + script de estrés |
| §4.1.4 tabla, total de filas y tiempo | E/F | `QueryResult.row_count/exec_ms` + formatter + RTT |
| §4.1.5 aislamiento de fallos y desconexiones | E/F/G | errores como respuesta, worker por conexión |
| §5 entregables 1–6 | A–H | ver §4 |
| §6 pruebas 1–5 | G | matriz §7 |
| §7 repo, PDF y demo en vivo | H | informe + README + ensayo |
| Rúbrica 4/4/5/3/4 | A–H | ver §0.3 |

### 0.3 Rúbrica → evidencia

| Criterio (pts) | Evidencia |
|---|---|
| Disco y thread-safety (4) | `StorageEngine` por hilo, `Value` 4 tipos, índice validado, TSan |
| Motor y evaluador AST (4) | filtros completos, proyección, promociones, prueba de fidelidad |
| Servidor TCP y pruebas (5) | 5 clientes, aislamiento, ≥1000/tabla, script de estrés |
| Informe y repo (3) | PDF + diagramas + protocolo + capturas |
| Demo en vivo (4) | compilar desde cero + demo reproducida |

---

## 1. Objetivo y punto de partida

El compilador ya está terminado (lexer, parser LL(1), catálogo, AST, analizador
semántico). El trabajo final consiste en **ejecutar** ese AST sobre datos reales en
disco y **exponerlo** por red a varios clientes concurrentes.

```
Cliente_i (TCP) --Hilo i--> Lexer → Parser → Semántico --Sync--> Ejecutor en Disco → Respuesta_i
```

### 1.1 Estado real

| Entregable | Estado | Trabajo |
|---|---|---|
| 1. Integración Disco-Catálogo | ~70% | `Value` y catálogo físico listos; falta adaptador por hilo |
| 2. Evaluador y Ejecutor AST | ~15% | Ordinales listos; falta `ExpressionEvaluator` y `QueryExecutor` |
| 3. Servidor TCP concurrente | 0% | `db_server`, `db_client`, protocolo, hilos |
| 4. Pruebas de carga/concurrencia | 0% | seeder 3×1000+, pruebas concurrentes |
| 5. Informe y repositorio | ~50% | informe integral + PDF |
| 6. Exposición | 0% | demo en vivo |

### 1.2 Prerrequisitos

1. ~~`Value` solo soporta `Int` y `VarChar`~~ → **resuelto en Fase A**
   (`ValueKind {Int, VarChar, Float, Bool}`, tags 2/3).
2. ~~**El AST no tiene `ordinal`**~~ → **resuelto en Fase B** (`AstNode`/`ProjItem.ordinal`,
   decorados por `analyze()`).
3. ~~**No hay literales booleanos** `TRUE`/`FALSE`~~ → **resuelto en Fase C**
   (41 producciones, `BoolLit`).
4. ~~**El catálogo no conoce ruta física ni columna clave**~~ → **resuelto en Fase B**
   (`heap_path`, `index_path`, `key_ordinal`).
5. ~~**El pipeline del compilador no es reutilizable** desde el servidor~~ → **resuelto
   en Fase E** (`compileSelect()` en `pipeline.*`, sin I/O ni `exit`).

---

## 2. Principios de diseño

### 2.1 Capas (sin ciclos)

```
common/ storage/ index/            Fase 1
lexer/ parser_ll1/                 P4-P5
semantic_analyzer/                 P6  (no depende de storage)
execution_engine/                  nuevo: semantic_analyzer + storage + index
network/                           nuevo: execution_engine
db_seed, db_server, db_client      ejecutables (main propio)
```

Librerías: `phase1_core` (actual) y `phase2_core` (ejecución + red). `phase2_core`
enlaza `phase1_core` y `Threads::Threads` como **PUBLIC**, para que todo ejecutable que
use `std::thread` enlace bien.

### 2.2 Modelo de concurrencia (rúbrica)

`PageManager` **no guarda descriptor abierto**: cada `read()`/`write()` abre el archivo
(`src/storage/PageManager.cpp:139`) y solo muta contadores `mutable` no atómicos. Por eso:

- **Una instancia de `PageManager`/`HeapFile`/`BTree` por consulta o por sesión**, con
  archivos propios. Se recomienda **por consulta**: costo despreciable (leer metadatos) y
  evita metadatos obsoletos.
- **El `Catalog` es inmutable** tras cargarse y se comparte en solo lectura (seguro).
- No se comparte ningún `PageManager` entre hilos: se evita la carrera sobre
  `page_reads_` y no hace falta `shared_mutex` para lecturas.
- `SIGPIPE` ignorado (`signal(SIGPIPE, SIG_IGN)` o `MSG_NOSIGNAL`).
- Hilos: `std::thread` por conexión (C++17). En apagado se cierra el socket de escucha y
  **se hacen `join`** de los hilos vivos; no se usan hilos sueltos accediendo a estado
  destruido.

### 2.3 Contrato de ejecución

- Proyección **por ordinal** resuelto en el AST.
- `WHERE` en postorden; `Scalar` usa `int64_t` para evitar overflow y promueve
  `INT → FLOAT` cuando se compara/mezcla con FLOAT.
- Índice **solo** para `columna_clave = INTEGER_LITERAL`, en cualquier conjunción de un
  `AND`; nunca bajo un `OR`. Solo si el índice **existe y tiene entradas**.
- Cualquier fallo de ejecución es un error de sesión, nunca una excepción que tumbe el
  worker; el servidor sigue atendiendo.
- Límites explícitos: sin `NULL`, sin `JOIN`, sin `NOT`, sin nombres calificados; una
  sola tabla en `FROM`.

---

## 3. Estructura de carpetas objetivo

```
src/
  semantic_analyzer/          (renombrado desde src/semantic)
    catalog.hpp/.cpp
    ast.hpp
    ast_builder.hpp/.cpp
    semantic.hpp/.cpp
    pipeline.hpp/.cpp         NUEVO: compileSelect() reutilizable
    semantic_cli.cpp
    schema.csv
  execution_engine/
    scalar.hpp/.cpp           Scalar (variant) + promociones + comparaciones
    literal.hpp/.cpp          parseo de lexemes a Scalar
    storage_engine.hpp/.cpp   TableScanner por hilo/consulta
    evaluator.hpp/.cpp        ExpressionEvaluator
    executor.hpp/.cpp         QueryExecutor + QueryResult
    formatter.hpp/.cpp        tabla de texto, filas y tiempo
    seeder.hpp/.cpp           pobla 3 tablas x >=1000
    db_seed.cpp
  network/
    protocol.hpp/.cpp
    tcp_server.hpp/.cpp
    tcp_client.hpp/.cpp
    db_server.cpp
    db_client.cpp
tests/
  test_scalar.cpp test_literal.cpp test_evaluator.cpp
  test_executor.cpp test_storage_engine.cpp test_seeder.cpp
  test_protocol.cpp test_server.cpp
```

Datos generados (no versionados): `data/<tabla>.db`, `index/<tabla>.db`,
`data/manifest.txt` (guarda `page_size` para que seeder y servidor coincidan).

Los tests unitarios se agregan como **suites del harness existente**
(`tests/test_main.cpp` + CMake), no como ejecutables con `main` duplicado. La suite
`server` puede iniciar `TCPServer` en **puerto 0** (efímero) dentro del proceso de test.

---

## 4. Fases de ejecución

Cada fase termina con build limpio, tests verdes y commit propio.

### Fase A — `Value` con FLOAT y BOOLEAN (completada)

**Archivos:** `src/common/Types.h`, `src/storage/Value.h/.cpp`,
`tests/test_value.cpp` (suite `value`), `tests/TestHarness.h`.

Hecho:
- `ValueKind { Int=0, VarChar=1, Float=2, Bool=3 }`.
- Constructores `Value(double)`, `Value(bool)` y `Value(const char*)` (evita que un
  literal de cadena caiga en `bool`); getters `asFloat()`, `asBool()`.
- Constructor plantilla para integrales (`size_t`, `unsigned`, `long`, …) que evita la
  ambigüedad entre `int32_t`/`double`/`bool` (el seeder usará `Value(i)` con `i` de tipo
  `size_t`). `bool` queda excluido y `Value(nullptr)` está borrado.
- Tag 2: 8 B IEEE-754 little-endian (se reinterpreta el `double` con `memcpy` a bits,
  pero los bytes del archivo se escriben a mano). Tag 3: 1 B.
- `serializedSize()`/`deserialize()` válidos para los cuatro tags, con validación de
  `len` (4, 8, 1, arbitrario para VARCHAR) y chequeo de punteros nulos.
- 17 pruebas nuevas: bytes exactos, round-trip, corrupción, encadenado de los 4 tipos,
  anchos enteros y buffer nulo.

**Aceptación (cumplida):** suite `value` 36 tests / 217 checks / 0 fallos; `ctest` 16/16.

### Fase B — Catálogo físico, ordinales y alineación de estructura (completada)

**Archivos:** `src/semantic_analyzer/*` (renombrado), `ast.hpp`, `semantic.cpp`,
`catalog.hpp/.cpp`, `README.md`, `CMakeLists.txt`, `tests/*`,
`src/semantic_analyzer/schema.csv`.

Tareas:
1. **Renombrar** `src/semantic/` → `src/semantic_analyzer/`:
   - `git mv` del directorio.
   - `#include "semantic/…"` → `#include "semantic_analyzer/…"` en `src/` y `tests/`.
   - Rutas en `CMakeLists.txt` y en los comandos de `README.md`/informes.
   - Verificar con `grep -rn '"semantic/'` que no queden referencias.
2. **Catálogo físico:** `Table` añade `heap_path`, `index_path`, `key_ordinal`.
   - Rutas **relativas**: `data/<tabla>.db` e `index/<tabla>.db`; el servidor las
     resuelve contra `--data-dir`.
   - `key_ordinal` = ordinal de la **única** columna `pk`; validar que sea `INT`.
     Sin PK → `key_ordinal = -1` (tabla sin índice, siempre scan).
   - Alias de compatibilidad: `using CatalogManager = Catalog;`.
3. **Case-insensitive:** normalizar a minúsculas en `Catalog::addColumn/find` y
   `Table::find`; `analyze()` resuelve sin distinguir mayúsculas y fija
   `ProjItem.name` al nombre canónico del catálogo.
4. **Ordinales en el AST:** `AstNode` (columna) y `ProjItem` añaden `int ordinal = -1`;
   `analyze()` lo rellena; `printDecoratedAst()` lo muestra.
5. Documentar en el CSV que la PK define la clave del índice.

**Aceptación:** `SELECT Nombre FROM Estudiantes` valida y la proyección resuelve a
`ordinal`; el AST decorado muestra `nombre [VARCHAR, #1]`; no quedan includes viejos.

**Estado:** completada. `src/semantic_analyzer/` sin includes viejos; catálogo con
`heap_path`/`index_path`/`key_ordinal`, `keyColumn()`, `validate()` y alias
`CatalogManager`; resolución case-insensitive de tablas/columnas; ordinales en
`ProjItem` y `AstNode`, visibles en el AST decorado. Suites `catalog`, `ast` y `semantic`
ampliadas; `ctest` 16/16.

### Fase C — Literales `TRUE` / `FALSE` (completada)

**Archivos:** `src/lexer/token.hpp`, `token.cpp`, `lexer.cpp`,
`src/parser_ll1/grammar.cpp`, `grammar.md`, `src/semantic_analyzer/ast.hpp`,
`ast_builder.cpp`, `semantic.cpp`, `tests/test_lexer.cpp`, `test_ast.cpp`,
`test_semantic.cpp`, `INFORME_PRACTICA5.md`, `README.md`.

Tareas:
- Tokens `KEYWORD_TRUE`, `KEYWORD_FALSE` (enum + `tokenTypeName` + `keywords()`).
- Gramática: producciones **40 y 41** al final (`primario → KEYWORD_TRUE | KEYWORD_FALSE`),
  sin renumerar 1–39; añadirlas a `allTerminals()` y a los FIRST documentados.
- `AstNode::Kind::BoolLit`; el builder guarda `lexeme` "TRUE"/"FALSE".
- El semántico tipa como `Boolean`.
- Documentar que `true`/`false` pasan a ser reservadas.

**Aceptación:** `SELECT * FROM estudiantes WHERE activo = TRUE;` válida; `--grammar`
reporta **41 producciones y 0 conflictos**.

**Estado:** completada. `KEYWORD_TRUE`/`KEYWORD_FALSE` en lexer y `tokenTypeName`;
producciones 40/41 y `allTerminals()`; `AstNode::Kind::BoolLit` tipado como `BOOLEAN` y
visible en el AST decorado; documentación actualizada. `--grammar`: 41 producciones,
120 celdas y 0 conflictos; `ctest` 16/16.

### Fase D — Poblador de datos (3 tablas × ≥1000) (completada)

**Archivos:** `src/execution_engine/seeder.hpp/.cpp`, `db_seed.cpp`,
`CMakeLists.txt`, `tests/test_seeder.cpp`.

Tareas:
- Generar de forma determinista `estudiantes`, `cursos`, `matriculas` según el catálogo,
  con **claves únicas** y al menos un FLOAT y un BOOLEAN por tabla cuando el esquema lo
  permita. Nombres cortos para no exceder `SlottedPage::maxTupleSize(page_size)`
  (`page_size - 12`).
- `--data-dir` (default `.`), `--rows` (default 1000), `--page-size` (default 4096),
  `--schema` y `--reset`. `--reset` borra `data/` e `index/`; sin `--reset`, si ya hay
  datos, aborta con mensaje claro.
- Crear directorios con `std::filesystem::create_directories`.
- Por tabla: `PageManager::open(data/<tabla>.db)`, insertar tuplas, `flush`, recolectar
  `RowID`; ordenar por clave y `BTree::bulkLoad` (precondición: orden no decreciente y
  árbol vacío).
- Escribir `data/manifest.txt` con `page_size` (y versión del formato).
- Validar: `recordCount`, `BTree::size() == filas`, y una búsqueda de control por clave.

**Aceptación:** `db_seed` deja 3 tablas × ≥1000 registros e índices válidos; re-ejecutar
sin `--reset` no duplica; con `--reset` reconstruye.

**Estado:** completada. `db_seed` puebla las 3 tablas del esquema por defecto (1000 filas
por tabla con page size 4096), escribe heaps, índices B+ y `data/manifest.txt`, valida
`recordCount`, `BTree::size()` y una búsqueda de control. Sin `--reset` aborta si ya hay
datos; con `--reset` borra `data/` e `index/`. La suite `seeder` cubre 1000 filas,
re-ejecución, reset, determinismo y un catálogo CSV alternativo; `ctest` 17/17.

### Fase E — Compilador reutilizable + motor de ejecución

**Archivos:** `src/semantic_analyzer/pipeline.hpp/.cpp`, `semantic_cli.cpp`,
`execution_engine/scalar.*`, `literal.*`, `evaluator.*`, `storage_engine.*`,
`executor.*`, `formatter.*`, `tests/test_scalar.cpp`, `test_literal.cpp`,
`test_evaluator.cpp`, `test_executor.cpp`, `test_storage_engine.cpp`.

Tareas:

**E.1 Compilador reutilizable (`pipeline.*`).** Extraer de `semantic_cli.cpp`:
```cpp
enum class ErrorStage { Lexical, Syntactic, Semantic, Execution };
struct CompileDiagnostic { ErrorStage stage; std::string message; int line, column; bool warning; };
struct CompileResult { bool ok; SelectStmt stmt; std::vector<CompileDiagnostic> diagnostics; };
CompileResult compileSelect(const std::string& sql, const Catalog& catalog);
```
Sin imprimir ni terminar el proceso. `semantic_cli` pasa a ser un envoltorio de esto.
El servidor usa `compileSelect` y convierte cada diagnóstico en respuesta `ERROR` con su
categoría. No se construye AST ni se ejecuta si falla una etapa previa.

**E.2 `Scalar` y literales.**
- `Scalar = variant<int64_t, double, std::string, bool>` + `DataType`.
- `fromValue(const Value&, DataType expected)`: convierte `Int→int64`, `Float→double`,
  `VarChar→string`, `Bool→bool`; si `Value::kind()` no coincide con `expected`, devuelve
  error (no `assert`).
- `parseLiteral(const AstNode&)`: `IntLit` con `std::from_chars` a `int64` (detecta
  desborde), `FloatLit` con `std::strtod` (acepta notación científica), `StringLit`
  directo (el lexer ya quitó las comillas y resolvió `''`), `BoolLit` por `kind`.
- Comparaciones: INT/INT en `int64`; si interviene FLOAT, ambos a `double`; VARCHAR
  lexicográfico; BOOLEAN solo `=`/`<>`. Orden solo numérico (consistente con el semántico).

**E.3 `ExpressionEvaluator`** (stateless): postorden; `Column → tuple.at(ordinal)`
validando antes `tuple.fieldCount() > ordinal`; `Unary`; `Binary` aritmético, relacional
y lógico (AND/OR con cortocircuito). Errores: división por cero, desborde aritmético
(usar `__builtin_add_overflow` o `int64`), tipo inesperado → error de ejecución.

**E.4 `StorageEngine`/`TableScanner`.**
- Se construye por consulta/sesión con `data_dir` y `page_size`; abre su propio
  `PageManager` de heap y, opcionalmente, de índice.
- `scanAll()` vía `HeapFile::Scan`.
- `scanByKey(int32_t)` vía `BTree::search` + `HeapFile::get`.
- **Índice válido solo si** el archivo existe, `BTree::open` devuelve `Ok` y
  `tree.size() > 0`; en cualquier otro caso `hasIndex() == false` y se usa scan. Si
  `indexScan` lanza (RowID stale), se captura como error de ejecución (o se reintenta por
  scan, configurable).

**E.5 `QueryExecutor`.**
```cpp
struct QueryResult {
    bool ok; std::string error; ErrorStage stage;
    std::vector<ProjItem> columns;
    std::vector<std::vector<Scalar>> rows;
    size_t row_count; double exec_ms; bool used_index;
};
```
- Detecta el predicado sargable recorriendo las conjunciones del `AND` (cualquier
  posición) buscando `Column(ordinal == key_ordinal) = IntLit`; si hay `OR`, no usa índice.
- Proyecta por `ProjItem.ordinal` (preserva orden y duplicados).
- Mide `exec_ms` (scan/índice + filtro + proyección; excluye red).
- Captura toda excepción y la devuelve como `QueryResult` con `stage = Ejecucion`.

**E.6 `formatter`.** Tabla con encabezados canónicos, alineación y tipos; FLOAT con
precisión suficiente (`std::setprecision(15)` o recorte de ceros); incluye
`filas=<n>` y `tiempo=<ms>`.

**Aceptación:** filtros con `= <> < > <= >=`, `AND`, `OR`, paréntesis; INT/FLOAT/VARCHAR/
BOOLEAN; `WHERE activo`; 0 filas sin error; índice vs scan con el mismo resultado;
división por cero y literales fuera de rango no tumban el proceso.

**Estado:** completada. `compileSelect()` vive en `semantic_analyzer/pipeline.*` y
`semantic_cli` solo imprime; `ErrorStage` añade `Execution` para el motor. `Scalar`
usa `int64_t` y promociona a `double`; el evaluador cortocircuita `AND`/`OR`, detecta
división por cero y desbordes; `TableScanner` degrada a scan si el índice falta o es
inválido; `QueryExecutor` usa índice solo con `clave = IntLit` en un `AND` sin `OR` y
`formatter` imprime tabla, `filas=` y `tiempo=`. Suites nuevas: `scalar` (13),
`literal` (11), `evaluator` (25), `storage_engine` (18) y `executor` (38; 39 con la alineación de encabezados), con
`ctest` 22/22 en ese momento. La Fase F movió las fuentes de `execution_engine` a
`phase2_core`, junto con `network` y `Threads::Threads`.

### Fase F — Red concurrente

**Archivos:** `network/protocol.*`, `tcp_server.*`, `tcp_client.*`, `query_service.*`,
`db_server.cpp`, `db_client.cpp`, `CMakeLists.txt`, `docs/protocolo.md`,
`tests/test_protocol.cpp`, `tests/test_server.cpp`.

**Protocolo** (`docs/protocolo.md`):
- Petición: `[len:u32 BE][sql UTF-8]`, `len <= 1 MiB`; `len == 0` se rechaza.
- Respuesta: `[status:u8][len:u32 BE][payload]`.
  `status`: `0=OK`, `1=LEXICO`, `2=SINTACTICO`, `3=SEMANTICO`, `4=EJECUCION`,
  `5=INTERNO`.
- `OK` payload: primera línea `filas=<n> tiempo_ms=<t>`, luego la tabla tabulada.
- `ERROR` payload: `linea L, columna C: mensaje`.
- Lectura/escritura en bucle hasta completar `len` (TCP fragmenta); `send` parcial
  manejado. Varias consultas por conexión (una trama = una sentencia).

Tareas:
- `TCPServer`: `socket/bind/listen/accept`, `SO_REUSEADDR`, `SIGPIPE` ignorado,
  `std::thread` por cliente, `join` en apagado, puerto 0 permitido con `boundPort()`.
- Cada worker: `compileSelect` + `QueryExecutor` con su propio `StorageEngine`; catálogo
  compartido en solo lectura.
- Preflight al arrancar: cargar catálogo, verificar heap de cada tabla y habilitar índice
  solo si existe y `size() > 0`; si falta un heap, error claro (no crash).
- `db_server --port 5432 --data-dir . --page-size 4096 --schema <csv>`.
- `db_client --host 127.0.0.1 --port 5432`: REPL; acumula hasta `;`; envía; imprime tabla,
  filas y tiempo; mide RTT en el cliente; maneja Ctrl+C y EOF.
- Aislamiento: SQL inválido → `ERROR` con categoría y la conexión sigue; desconexión
  abrupta → el worker termina y libera recursos sin afectar a otros.

**Aceptación:** 5 clientes simultáneos (misma y distintas tablas) reciben exactamente su
resultado; un cliente inválido o desconectado no afecta al resto; `0 filas` responde bien.

**Estado:** completada. `phase2_core` contiene ejecución + red y propaga `Threads::Threads`.
`protocol` maneja tramas BE, límites y lectura/escritura parcial; `TCPServer` usa un hilo
por cliente, `poll` para el accept, `SO_REUSEADDR`, `SIGPIPE` ignorado y `join` al parar.
`query_service` mapea errores a `status` y arma los payloads `OK`/`ERROR`; `db_server`
hace preflight con `TableScanner` sin crear archivos; `db_client` es un REPL con RTT.
Suites nuevas: `protocol` (26) y `server` (13; 14 con la liberación de hilos), con `ctest` 24/24.

### Fase G — Pruebas de carga y concurrencia

**Archivos:** `tests/test_server.cpp`, `scripts/stress_clients.sh`, `CMakeLists.txt`.

Tareas:
- Suites unitarias: `scalar`, `literal`, `evaluator`, `executor`, `storage_engine`,
  `seeder`, `protocol`.
- Integración `server`: `TCPServer` en puerto 0 dentro del proceso; 5 hilos cliente con
  consultas distintas (misma tabla y tablas distintas); comparar con la referencia
  secuencial.
- Caos: consultas con error léxico/sintáctico/semántico intercaladas; cierre abrupto de
  un cliente (`SO_LINGER`/`close`); consulta de 0 filas; 2 clientes en la misma tabla.
- Verificar que la respuesta trae filas y tiempo, y que las tramas no se mezclan.
- Build aparte con `-fsanitize=thread -g` para `server` y `executor`; TSan limpio.

**Aceptación:** todas las suites verdes; TSan sin carreras; script de estrés reproducible.

**Estado:** completada. `test_server` mantiene 14 checks e incluye 5 clientes concurrentes,
errores intercalados, misma tabla/tablas distintas, 0 filas, cierre abrupto y verificación
de `filas=`/`tiempo_ms=`. `scripts/stress_clients.sh` puebla 1,000 filas por tabla en un
directorio temporal, levanta el servidor en puerto efímero, lanza 5 clientes, comprueba
resultados (42 comprobaciones) y simula un cierre abrupto. `CMakeLists.txt` expone
`EDA_ENABLE_TSAN` para el build con TSan. Cierre: `ctest` 24/24 y TSan 24/24.

### Fase H — Informe, README y exposición

**Archivos:** `INFORME_TRABAJO_FINAL.md` (+ PDF), `README.md`, `docs/protocolo.md`,
`docs/figures/*.dot|png`.

Tareas:
- Diagrama de arquitectura cliente-servidor multihilo (Graphviz).
- Estrategia de sincronización (PageManager por consulta/hilo, catálogo inmutable,
  join de hilos, SIGPIPE).
- Descripción del protocolo, límites y categorías de error.
- Capturas de ejecución concurrente (5 clientes, misma y distintas tablas).
- README: compilar, `db_seed`, `db_server`, `db_client`, pruebas y TSan.
- Ensayo: compilar desde cero, sembrar, 5 clientes, errores y desconexión abrupta.

**Aceptación:** PDF en repo y aula; demo reproducible en <10 min.

**Estado:** completada. `INFORME_TRABAJO_FINAL.md` y `INFORME_TRABAJO_FINAL.pdf`
(documento de 14 páginas) cubren arquitectura, sincronización, protocolo, pruebas,
evidencias y demo. El diagrama se genera desde `docs/figures/arquitectura_final.dot` y las
capturas están en `docs/evidencias/` (`concurrencia_5_clientes.txt`, `consultas_seccion6.txt`,
`stress_5_clientes.txt` y `stress_5_clientes.png`). `README.md` y `docs/protocolo.md`
enlazan el informe y la demo. Verificación: build limpio, `ctest` 24/24, TSan 24/24,
`stress_clients.sh` 42/42 normal y 42/42 con TSan.

---

## 5. Cambios de CMake

```cmake
find_package(Threads REQUIRED)

# phase1_core: sin cambios de fuentes salvo las rutas de semantic_analyzer.
add_library(phase1_core STATIC
  # ... existentes ...
  src/semantic_analyzer/catalog.cpp
  src/semantic_analyzer/ast_builder.cpp
  src/semantic_analyzer/semantic.cpp
  src/semantic_analyzer/pipeline.cpp
)

# phase2_core: ejecucion + red; propaga Threads a quien la enlace.
add_library(phase2_core STATIC
  src/execution_engine/scalar.cpp src/execution_engine/literal.cpp
  src/execution_engine/evaluator.cpp src/execution_engine/storage_engine.cpp
  src/execution_engine/executor.cpp src/execution_engine/formatter.cpp
  src/execution_engine/seeder.cpp
  src/network/protocol.cpp src/network/tcp_server.cpp src/network/tcp_client.cpp
)
target_link_libraries(phase2_core PUBLIC phase1_core Threads::Threads)
target_include_directories(phase2_core PUBLIC src)

add_executable(db_seed   src/execution_engine/db_seed.cpp)
add_executable(db_server src/network/db_server.cpp)
add_executable(db_client src/network/db_client.cpp)
foreach(t db_seed db_server db_client)
  target_link_libraries(${t} PRIVATE phase2_core)
endforeach()

# El harness `tests` enlaza phase2_core para las suites nuevas.
target_link_libraries(tests PRIVATE phase2_core)
# Fuentes nuevas del harness:
#   tests/test_scalar.cpp test_literal.cpp test_evaluator.cpp
#   test_executor.cpp test_storage_engine.cpp test_seeder.cpp
#   test_protocol.cpp test_server.cpp
add_test(NAME scalar          COMMAND tests --suite scalar)
add_test(NAME literal         COMMAND tests --suite literal)
add_test(NAME evaluator       COMMAND tests --suite evaluator)
add_test(NAME executor        COMMAND tests --suite executor)
add_test(NAME storage_engine  COMMAND tests --suite storage_engine)
add_test(NAME seeder          COMMAND tests --suite seeder)
add_test(NAME protocol        COMMAND tests --suite protocol)
add_test(NAME server          COMMAND tests --suite server)
```

Sin `GLOB`; fuentes explícitas. `tests/test_main.cpp` declara y engancha las suites
nuevas.

---

## 6. Matriz de pruebas (rúbrica + §6)

| Requisito | Prueba |
|---|---|
| Proyección total/parcial | `executor`: `SELECT *` vs columnas; orden y duplicados |
| Filtros simples/compuestos | `executor`: `= <> < > <= >=`, `AND`, `OR`, paréntesis |
| Distintos tipos | `executor`: INT, FLOAT, VARCHAR, BOOLEAN (`WHERE activo`) |
| Literales TRUE/FALSE | `evaluator`: `activo = TRUE`, `activo = FALSE` |
| 0 filas sin error | `executor` + `server`: filtro sin coincidencias |
| Promoción INT→FLOAT | `evaluator`: `promedio > 15`, `edad = 18.0` |
| División/overflow | `evaluator`: `1/0`, `INT_MAX + 1` → error de ejecución |
| Índice vs scan | `storage_engine`: mismo resultado; índice ausente → scan |
| ≥1000 registros/tabla | `seeder` + `db_seed` |
| Case-insensitive | `semantic`: `SELECT Nombre FROM Estudiantes` |
| 5 clientes, misma tabla | `server` |
| 5 clientes, tablas distintas | `server` |
| Resultado con filas + tiempo | `server`/`protocol`: parsear metadatos |
| Aislamiento de errores (3 tipos) | `server`: léxico, sintáctico, semántico |
| Desconexión abrupta | `server` + demo |
| Sin data races | build `-fsanitize=thread` |

---

## 7. Cronograma (9/dic)

| Día | Fase |
|---|---|
| Sáb 28 – Dom 29 | A (hecha) + B (rename/catálogo/ordinales) |
| Lun 30 | C (`TRUE`/`FALSE`) + inicio D (seeder) |
| Mar 1 – Mié 2 | D + E.1/E.2 (compilador + Scalar/literales) |
| Jue 3 – Vie 4 | E.3–E.6 (evaluador, storage, executor, formatter) |
| Sáb 5 | F (red: protocolo, servidor, cliente) |
| Dom 6 | G (concurrencia + TSan) |
| Lun 7 | H (informe + README + PDF) |
| Mar 8 | Buffer / correcciones |
| Mié 9 | Entrega |
| Vie 11 | Exposición |

---

## 8. Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| Índice ausente/vacío → 0 filas falsas | Validar existencia + `size() > 0`; fallback a scan |
| `page_size` distinto entre seeder y servidor | `--page-size` + `data/manifest.txt`; validar al abrir |
| Esquema desalineado → lectura OOB en `Tuple::at` | Validar `fieldCount()` antes de proyectar/filtrar |
| CMake: `std::thread` sin `-pthread` | `phase2_core` enlaza `Threads::Threads` **PUBLIC** |
| Case-sensitive en catálogo | Normalizar a minúsculas al cargar/buscar |
| Literales mal parseados | `from_chars`/`strtod` con validación de consumo y rango |
| Overflow / división por cero | `int64` + operaciones verificadas; error de ejecución |
| Data races | Instancias por consulta/hilo, catálogo inmutable, TSan |
| `BTree` solo igualdad | Índice solo para `clave = INT`; rangos → scan |
| FLOAT con igualdad exacta | Documentar; comparación binaria exacta |
| Cambiar la gramática afecta P5 | Producciones 40/41 al final; tests de regresión |
| Renombrar `semantic` | `git mv` + grep de includes + CMake + docs |
| Tiempo | Orden B→H; el compilador se reutiliza entero |

---

## 9. Definición de terminado (global)

- `cmake --build build` sin warnings nuevos y `ctest` 100% verde (24 suites actuales).
- Módulos en `src/lexer`, `src/parser_ll1`, `src/semantic_analyzer`,
  `src/execution_engine`, `src/network`.
- `db_seed` puebla 3 tablas × ≥1000 registros con índice y `manifest.txt`.
- `db_server` atiende ≥5 clientes concurrentes (misma y distintas tablas) con resultados
  correctos, filas y tiempo, y errores aislados por sesión.
- `db_client` renderiza tablas, filas y tiempo; sobrevive a consultas inválidas y a la
  desconexión de otros clientes.
- TSan sin carreras en `server`/`executor`.
- Informe final PDF (arquitectura, sincronización, protocolo, capturas) en repo y aula;
  demo reproducible desde cero.
