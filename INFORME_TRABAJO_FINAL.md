---
title: "Motor de Ejecución SQL en Disco y Servidor Concurrente"
subtitle: "Informe técnico del trabajo final — Fases 1 y 2 integradas"
author: "Equipo de Estructuras de Datos Avanzadas"
date: "Diciembre de 2026"
lang: es
toc: true
toc-depth: 2
geometry: margin=2.2cm
fontsize: 10pt
mainfont: "DejaVu Sans"
monofont: "DejaVu Sans Mono"
---

# Resumen ejecutivo

El proyecto implementa un motor de base de datos relacional para consultas `SELECT`
en C++17, con almacenamiento en disco, índice B+ tree, compilador SQL y un servidor
TCP concurrente. La solución integra las dos fases del curso: el almacenamiento
paginado con índice de la Fase 1 y el front-end SQL de la Fase 2, y añade el motor de
ejecución y la capa de red del trabajo final.

El servidor atiende cada conexión en un hilo independiente. Cada consulta compila su
propio AST, abre su propio `TableScanner` y su propio `PageManager`, y comparte con los
demás hilos únicamente un catálogo inmutable. El resultado se envía al cliente mediante
un protocolo binario con longitud explícita, estados de error diferenciados y límites de
tamaño. La verificación incluye 24 suites de pruebas, una carga con 5 clientes
concurrentes, errores intercalados, consultas de 0 filas, cierre abrupto y ejecución con
ThreadSanitizer.

La entrega se completa con el diagrama de arquitectura, la estrategia de sincronización,
la descripción del protocolo, las evidencias de ejecución concurrente y una guía de
demostración reproducible en menos de diez minutos.

# 1. Introducción

Una base de datos relacional debe resolver tres problemas al mismo tiempo: interpretar
consultas, acceder a datos persistidos y atender a varios usuarios sin mezclar sus
resultados. Este proyecto aborda los tres en una implementación académica, sin
dependencias externas de red o de almacenamiento, y con énfasis en la claridad de los
límites entre módulos.

El alcance es deliberadamente acotado: el sistema ejecuta `SELECT` sobre tablas creadas
por el poblador `db_seed`; no implementa `INSERT`, `UPDATE`, `DELETE`, `JOIN` ni
agregaciones. Esa decisión permite concentrar el trabajo final en la integración
extremo a extremo y en la concurrencia de lectura, que es el objetivo central de la
evaluación.

El flujo general es:

```
db_client  --TCP-->  db_server (hilo por cliente)
                         |
                         +--> Lexer -> Parser LL(1) -> Semantico
                         |
                         +--> QueryExecutor -> TableScanner -> Heap / B+ tree
                         |
                         +--> formatter -> respuesta TCP
```

# 2. Objetivos

## 2.1 Objetivo general

Diseñar e implementar un servidor de consultas SQL concurrente que integre el
almacenamiento en disco, el compilador SQL y una capa de red TCP, manteniendo resultados
correctos y aislamiento de fallos entre clientes.

## 2.2 Objetivos específicos

- Ejecutar consultas `SELECT` reales sobre al menos tres tablas con 1,000 registros cada
  una.
- Evaluar filtros `WHERE` y proyectar columnas a partir del AST tipado.
- Usar el índice B+ tree cuando la consulta busca por clave entera y recurrir a full scan
  en los demás casos.
- Atender al menos cinco clientes simultáneos sin mezcla de tramas ni corrupción.
- Aislar errores de compilación, errores de ejecución y desconexiones abruptas.
- Documentar la arquitectura, el protocolo, la sincronización y las evidencias de prueba.

# 3. Arquitectura general

La arquitectura separa clientes, red, servidor, ejecución y almacenamiento. La Figura 1
muestra el recorrido de una consulta y los elementos que se comparten o se crean por
consulta.

![Arquitectura cliente-servidor multihilo del motor SQL.](docs/figures/arquitectura_final.png){width=90%}

Los clientes son procesos independientes `db_client`. El servidor `db_server` mantiene un
socket de escucha, acepta conexiones y crea un `std::thread` por cliente. Cada worker lee
una trama, compila y ejecuta la sentencia, formatea la respuesta y vuelve a esperar. El
catálogo es inmutable; los cursores, buffers y páginas se crean por consulta.

La Figura 2 es una captura real de la carga automatizada con cinco clientes. El script
comprueba 42 condiciones, incluyendo resultados esperados, ausencia de mezcla de tramas,
errores intercalados, cierre abrupto y ausencia de reportes de ThreadSanitizer.

![Captura de la carga concurrente con cinco clientes y 42 comprobaciones.](docs/evidencias/stress_5_clientes.png){width=96%}

# 4. Componentes

## 4.1 Almacenamiento e índice (Fase 1)

El almacenamiento usa páginas de 4,096 bytes por defecto. El heap se organiza con
páginas ranuradas (*slotted pages*), de modo que cada página contiene una cabecera, una
zona de ranuras y los registros. `PageManager` administra la lectura y escritura de
páginas; `HeapFile` recorre el heap y entrega `Tuple`; `Tuple` y `Value` representan los
registros y sus tipos.

El índice es un B+ tree construido sobre las claves enteras de la tabla. El árbol se
carga en bloque con `bulkLoad` durante el poblado y se abre por consulta para las
búsquedas por clave. La altura del árbol se mantiene mínima y cada nodo cabe entero en
una página. El encadenado de hojas permite recorrer rangos en el futuro, aunque el
ejecutor actual usa el índice para igualdad exacta.

`db_seed` genera el catálogo por defecto con tres tablas:

| Tabla | Columnas | Clave indexada |
|---|---|---|
| `estudiantes` | `id`, `nombre`, `edad`, `promedio`, `activo` | `id` |
| `cursos` | `id`, `titulo`, `creditos` | `id` |
| `matriculas` | `id`, `estudiante_id`, `curso_id`, `nota` | `id` |

El manifiesto `data/manifest.txt` registra la versión de formato, el tamaño de página, la
cantidad de filas y la clave indexada de cada tabla. El servidor hace preflight de los
heaps al arrancar: si falta un heap, falla con un mensaje que indica ejecutar `db_seed`.
Un índice ausente o inválido no impide arrancar; en ese caso se usa full scan.

## 4.2 Front-end SQL (Fase 2)

El front-end se ejecuta dentro del worker y consta de tres etapas:

1. **Lexer:** convierte el texto SQL en tokens con línea y columna.
2. **Parser LL(1):** analiza la gramática con pila y tabla predictiva, sin recursión.
3. **Analizador semántico:** resuelve tablas y columnas contra el catálogo, comprueba
   tipos y construye un AST decorado con ordinales y tipos de resultado.

La función `compileSelect()` encapsula el pipeline y devuelve un `CompileResult` con el
AST o con diagnósticos que indican etapa, línea, columna y mensaje. El servidor no imprime
diagnósticos ni termina el proceso: los convierte en respuestas de error y mantiene viva
la conexión.

El subconjunto aceptado es:

- `SELECT` con lista de columnas o `*`, sobre una sola tabla.
- `FROM` con una tabla del catálogo.
- `WHERE` opcional con comparaciones `=`, `<>`, `<`, `>`, `<=`, `>=`.
- Operadores lógicos `AND` y `OR` con paréntesis.
- Literales enteros, reales, cadenas y booleanos.

No se aceptan `NOT`, `JOIN`, `NULL`, nombres calificados ni subconsultas. El índice se usa
solo cuando el `WHERE` contiene una igualdad entre la clave entera y un literal entero,
dentro de una conjunción sin `OR`; en cualquier otro caso se recorre el heap completo.

## 4.3 Motor de ejecución (Fase E)

`QueryExecutor` recibe el `SelectStmt` tipado y un `QueryOptions` con el directorio de
datos, el tamaño de página y las políticas de índice. Para cada consulta:

1. Busca la tabla en el catálogo.
2. Crea un `TableScanner` propio y abre el heap y, si existe, el índice.
3. Decide entre `scanByKey` y `scanAll`.
4. Evalúa el `WHERE` sobre cada tupla con `ExpressionEvaluator`.
5. Proyecta las columnas solicitadas y acumula las filas.
6. Calcula `tiempo_ms` y devuelve un `QueryResult`.

`ExpressionEvaluator` es sin estado compartido: recibe una tupla y el nodo del AST, y
devuelve un `Scalar` o un error. Las promociones numéricas de entero a real se resuelven
en el evaluador. La proyección usa los ordinales y tipos que dejó el analizador
semántico, por lo que no necesita volver a buscar nombres en el catálogo.

El ejecutor materializa las tuplas en un `std::vector` antes de filtrar. Con 1,000 filas
por tabla el costo de memoria es bajo y el código es fácil de auditar. Para tablas
grandes convendría un recorrido en streaming; esa es una línea de trabajo futuro
explícita.

## 4.4 Capa de red (Fase F)

`db_server` carga el catálogo, hace preflight, crea un `TCPServer` con un handler que
llama a `executeQuery()` y espera señales. `TCPServer` configura `SO_REUSEADDR`, hace
`bind`, `listen` y `poll` sobre el socket de escucha. El listener es no bloqueante para
que una señal de parada no deje el `accept` bloqueado; el socket aceptado se devuelve a
modo bloqueante para que el worker use lectura y escritura normales.

`db_client` es un REPL que acumula líneas hasta un `;` sin confundir los puntos y coma
dentro de literales. Muestra la tabla, `filas=`, `tiempo_ms=` y su propio RTT. `Ctrl+D`
cierra el REPL; `Ctrl+C` interrumpe también una espera de red en curso gracias a un
`poll()` sobre la entrada estándar y a un indicador `sig_atomic_t` consultado por las
funciones de I/O.

# 5. Concurrencia y sincronización

## 5.1 Modelo de ejecución

El servidor usa un hilo por conexión. No hay un pool en esta versión. El hilo principal
ejecuta `serve()` y acepta conexiones; cada conexión se atiende en un worker que
permanece vivo mientras el cliente mantenga el socket abierto. Un cliente puede enviar
varias sentencias por la misma conexión.

La decisión de crear un hilo por cliente simplifica el aislamiento: el estado de lectura,
el parser y el ejecutor pertenecen a un solo hilo. El límite práctico es la cantidad de
conexiones simultáneas que el sistema operativo y la memoria permitan; para un servidor
de producción convendría un pool con límite y timeout.

## 5.2 Estado compartido y estado por consulta

| Recurso | Ámbito | Protección |
|---|---|---|
| `Catalog` | Compartido por todos los workers | Inmutable después de cargar; se pasa por referencia constante |
| `TableScanner` | Una instancia por consulta | Sin compartir entre hilos |
| `PageManager` del heap | Uno por `TableScanner` | Sin compartir entre hilos |
| `PageManager` del índice | Uno por `TableScanner` | Sin compartir entre hilos |
| `BTree` | Uno por consulta | Sin compartir; apunta a su propio `PageManager` |
| Lista de clientes activos | Compartida en `TCPServer` | `std::mutex` |
| Bandera de parada | Compartida | `std::atomic<bool>` |
| Hilos workers | Solo el hilo de `serve()` los crea y los une | `std::mutex` + flag `std::atomic<bool>` por worker; `join()` al terminar cada cliente |

La pieza clave es que `PageManager` no es thread-safe y el B+ tree guarda un puntero a su
`PageManager`. Por eso no se comparte un `TableScanner` entre hilos: cada consulta abre
su propio heap y su propio índice. El sistema operativo permite varias lecturas
independientes sobre los mismos archivos; cada descriptor tiene su propio cursor, de modo
que no hay carreras sobre `seekg`/`read`.

El catálogo se construye antes de aceptar clientes y no se modifica durante la vida del
servidor. Al ser de solo lectura, puede compartirse sin mutex. Esta es una decisión
consciente: no se necesita un `shared_mutex` si no hay escritores. Si en el futuro se
agregan `INSERT`/`UPDATE`/`DELETE`, el catálogo y el almacenamiento necesitarán un modelo
de transacciones y bloqueos.

## 5.3 Ciclo de vida y parada

`TCPServer::stop()` activa la bandera atómica y hace `shutdown(SHUT_RDWR)` sobre todos los
sockets de clientes activos. Esto desbloquea las lecturas de los workers. `serve()` sale
del bucle, cierra el listener y hace `join()` de todos los hilos antes de retornar.

Mientras el servidor está activo, cada worker marca un flag atómico `done` al cerrar su
socket. En cada vuelta del bucle de `accept`, `serve()` hace `join()` de los workers
terminados y los retira de la lista, de modo que los recursos de un hilo finalizado
(pila, descriptor y entrada en la lista) se liberan sin esperar al apagado del servidor.

En `db_server`, el manejador de `SIGINT`/`SIGTERM` solo escribe un byte en un pipe. Un hilo
watcher hace `poll()` sobre el pipe y llama a `stop()` desde contexto de hilo normal, no
desde el manejador de señal. Así se evita tocar estructuras de C++ desde una función de
señal, que solo puede usar operaciones async-signal-safe.

`SIGPIPE` se ignora globalmente y `writeExact()` usa `MSG_NOSIGNAL` cuando está disponible.
Un cliente que se desconecta durante una escritura no debe tumbar el proceso completo.

## 5.4 Aislamiento de fallos

Un error de compilación no cierra la conexión: el worker devuelve un payload de error y
vuelve a leer. Un error de ejecución tampoco cierra la conexión. Una desconexión abrupta
hace que `readRequest()` falle; el worker elimina su socket de la lista, cierra el
descriptor y termina. Los demás workers no se ven afectados.

La carga automatizada verifica explícitamente este comportamiento:

- Un cliente envía errores léxico, sintáctico y semántico y después consultas válidas por
  la misma conexión.
- Un cliente se cierra abruptamente mientras los demás siguen trabajando.
- El servidor sigue vivo y atiende una consulta final.
- No se mezclan tramas entre clientes que consultan la misma tabla ni entre clientes que
  consultan tablas distintas.

# 6. Protocolo de comunicación

El protocolo usa tramas binarias con longitud explícita en big-endian. TCP es un flujo de
bytes y no conserva los límites de escritura; por eso ambos extremos leen hasta completar
el tamaño declarado.

## 6.1 Petición

```
+----------------+---------------------------+
| len: u32 BE    | sql: len bytes (UTF-8)    |
+----------------+---------------------------+
```

- `len` es la cantidad de bytes de SQL.
- `len == 0` es inválido.
- `len > 1,048,576` (1 MiB) es inválido y el servidor cierra la conexión.
- El `;` final forma parte del texto SQL.
- Una conexión puede enviar varias peticiones consecutivas.

## 6.2 Respuesta

```
+------------+----------------+---------------------------+
| status: u8 | len: u32 BE    | payload: len bytes        |
+------------+----------------+---------------------------+
```

| `status` | Nombre | Significado |
|---:|---|---|
| 0 | `OK` | consulta ejecutada |
| 1 | `LEXICO` | error del analizador léxico |
| 2 | `SINTACTICO` | error del parser |
| 3 | `SEMANTICO` | tabla/columna/tipo inválido |
| 4 | `EJECUCION` | error al abrir o recorrer datos |
| 5 | `INTERNO` | excepción no controlada o fallo del servidor |

El payload de una respuesta `OK` comienza con:

```
filas=<n> tiempo_ms=<t>
```

Luego viene la tabla tabulada por ` | `, con encabezados y una línea de guiones. El
`tiempo_ms` lo mide el servidor e incluye apertura del scanner, recorrido, filtro y
proyección; no incluye el viaje por la red. El cliente mide aparte su RTT.

El payload de error tiene la forma:

```
linea L, columna C: mensaje
```

Los errores de compilación usan la posición real del token. Los errores de ejecución usan
`linea 0, columna 0` porque no corresponden a un token concreto. Un error no cierra la
conexión; una trama inválida sí, porque no hay forma segura de resincronizar un flujo
binario después de una longitud corrupta.

## 6.3 Límites y lectura fragmentada

La respuesta tiene un límite de 64 MiB para que un cliente no reserve memoria arbitraria
ante una cabecera manipulada. Las funciones `readExact()` y `writeExact()` repiten
`recv()`/`send()` hasta completar el tamaño, manejan `EINTR` y detectan cierre del peer.
`readResponse()` valida el estado antes de reservar el payload.

La combinación de longitud explícita, big-endian y lectura exacta es lo que evita que dos
respuestas concurrentes se mezclen: cada worker escribe una trama completa en su propio
socket y cada cliente lee exactamente la cabecera y el payload que le corresponden.

# 7. Flujo completo de una consulta

1. El usuario escribe una sentencia terminada en `;` en `db_client`.
2. El cliente codifica `[len][sql]` y la envía.
3. El listener acepta la conexión y crea un worker.
4. El worker lee la petición con `readRequest()`.
5. `executeQuery()` llama a `compileSelect()` con el catálogo inmutable.
6. Si hay error de compilación, se mapea la etapa a `LEXICO`, `SINTACTICO` o `SEMANTICO`
   y se devuelve el diagnóstico.
7. Si compila, `QueryExecutor` abre un `TableScanner` propio.
8. El scanner elige índice o full scan según la consulta.
9. El evaluador aplica el `WHERE` y el proyector arma cada fila.
10. `formatter` genera `filas=`, `tiempo_ms=` y la tabla.
11. El worker codifica `[status][len][payload]` y la envía.
12. El cliente imprime el resultado y su RTT; el worker vuelve a esperar.

# 8. Pruebas y evidencias

## 8.1 Suites automatizadas

El proyecto usa un harness propio, sin frameworks externos. `ctest` ejecuta 24 suites y
todas deben quedar verdes. La Tabla 1 resume los casos y comprobaciones de cada suite.

| Suite | Casos / checks | Resultado |
|---|---:|---|
| `value` | 36 tests, 217 checks | OK |
| `tuple` | 24 tests, 91 checks | OK |
| `datagen` | 33 tests, 62,383 checks | OK |
| `storage` | 44 tests, 11,908 checks | OK |
| `tree_printer` | 5 tests, 43 checks | OK |
| `page_manager` | 10 tests, 201,097 checks | OK |
| `btree_node` | 9 tests, 98 checks | OK |
| `btree_write` | 14 tests, 11,301 checks | OK |
| `btree_read` | 12 tests, 6,222 checks | OK |
| `invariants` | 5 tests, 629 checks | OK |
| `test_lexer` | 48 checks | OK |
| `test_token` | 43 checks | OK |
| `test_parser` | 31 checks | OK |
| `test_catalog` | 33 checks | OK |
| `test_ast` | 13 checks | OK |
| `test_semantic` | 28 checks | OK |
| `test_seeder` | 23 checks | OK |
| `test_scalar` | 13 checks | OK |
| `test_literal` | 11 checks | OK |
| `test_evaluator` | 25 checks | OK |
| `test_storage_engine` | 18 checks | OK |
| `test_executor` | 39 checks | OK |
| `test_protocol` | 26 checks | OK |
| `test_server` | 14 checks | OK |

Tabla 1. Suites y comprobaciones. `ctest`: 24/24 suites exitosas.

Las suites específicas cubren, entre otros puntos:

- Serialización y deserialización de valores, tuplas y páginas.
- Inserción, splits, búsquedas y recorrido del B+ tree.
- Tokens, errores léxicos, gramática LL(1) y AST.
- Resolución semántica de tablas, columnas, tipos y ordinales.
- Evaluación de expresiones, proyección, filtros y ejecución sobre disco.
- Formato de tablas y respuestas.
- Protocolo: tramas válidas, longitudes inválidas, estados y límites.
- Servidor: 5 clientes, misma tabla y tablas distintas, errores, 0 filas, cierre abrupto
  y comparación contra una referencia secuencial.

## 8.2 Carga y concurrencia

`scripts/stress_clients.sh` puebla un directorio temporal con 1,000 filas por tabla,
levanta `db_server` en un puerto efímero y lanza 5 `db_client` en paralelo. La carga
mezcla:

- Consultas sobre la misma tabla.
- Consultas sobre tablas distintas.
- Errores léxicos, sintácticos y semánticos intercalados con consultas válidas.
- Una consulta de 0 filas.
- Un full scan.
- Un cierre abrupto de un cliente.
- Una consulta final después del cierre abrupto.

El script verifica 42 condiciones y falla con código distinto de cero si alguna no se
cumple. La ejecución usada como evidencia terminó con:

```
Resumen: 42 OK, 0 FAIL
```

La salida completa está en `docs/evidencias/stress_5_clientes.txt` y su captura en
`docs/evidencias/stress_5_clientes.png`. Además, se conserva una sesión concurrente
controlada con las salidas de los cinco clientes en
`docs/evidencias/concurrencia_5_clientes.txt`.

## 8.3 Evidencia de una sesión concurrente

La siguiente transcripción resume una ejecución con cinco clientes simultáneos. Los
clientes 1 y 2 usan la misma tabla, los clientes 3 y 4 usan tablas distintas y el cliente
5 envía un error semántico seguido de una consulta válida por la misma conexión.

```
== Cliente 1: misma tabla estudiantes, busqueda por clave y full scan ==
sql> filas=1 tiempo_ms=0.311
id | nombre
---+-------
7  | Est7
[cliente] RTT=2.197 ms
sql> filas=1 tiempo_ms=13.237
id | nombre
---+-------
7  | Est7
[cliente] RTT=14.663 ms

== Cliente 3: tabla cursos, fila existente y 0 filas ==
sql> filas=1 tiempo_ms=0.279
titulo
------
Curso3
[cliente] RTT=1.813 ms
sql> filas=0 tiempo_ms=0.198
id | titulo | creditos
---+--------+---------

== Cliente 5: error semantico seguido de consulta valida ==
sql> ERROR [SEMANTICO] linea 1, columna 8:
     la columna 'nope' no pertenece a la tabla 'estudiantes'
[cliente] RTT=1.375 ms
sql> filas=1 tiempo_ms=0.300
id
--
1
[cliente] RTT=1.898 ms
```

Los tiempos son ilustrativos y dependen de la máquina y de la caché. En esta ejecución se
observa la diferencia esperada entre una búsqueda por clave (submilisegundo) y un full
scan sobre 1,000 filas (decenas de milisegundos), sin que eso afecte la corrección.

La Tabla 2 relaciona cada prueba exigida en la sección 6 del enunciado con su evidencia.
La transcripción `docs/evidencias/consultas_seccion6.txt` es una sesión real de `db_client`
contra 1,000 filas por tabla con proyección completa y parcial, filtros compuestos sobre
INT, FLOAT, VARCHAR y BOOLEAN, una consulta de 0 filas, los tres tipos de error y una
consulta válida posterior por la misma conexión.

| Prueba (§6 del enunciado) | Evidencia |
|---|---|
| 1. Proyección completa y parcial | `consultas_seccion6.txt` (`SELECT *` y `SELECT nombre, promedio`); suite `executor` |
| 2. Filtros simples y compuestos | `consultas_seccion6.txt` (`AND`, `OR`, paréntesis; INT, FLOAT, VARCHAR, BOOLEAN); suites `evaluator` y `executor` |
| 3. Consultas sin coincidencias | `consultas_seccion6.txt` (`filas=0`); cliente 3 de la sección 8.3; suite `server` |
| 4. Concurrencia sobre la misma tabla | `stress_5_clientes.txt`, `concurrencia_5_clientes.txt`; suite `server` |
| 5. Errores y desconexiones abruptas | `consultas_seccion6.txt` (LEXICO, SINTACTICO, SEMANTICO); `stress_5_clientes.txt` (cierre abrupto); suite `server` |

Tabla 2. Trazabilidad de las pruebas de la sección 6.

## 8.4 Sanitizers

La Fase G se verificó con AddressSanitizer/UBSan y con ThreadSanitizer. El build de TSan
se genera con una opción de CMake:

```bash
cmake -S . -B build-tsan -DEDA_ENABLE_TSAN=ON
cmake --build build-tsan -j"$(nproc)"
ctest --test-dir build-tsan --output-on-failure
```

Resultados de la verificación:

| Verificación | Resultado |
|---|---|
| `ctest` normal | 24/24 |
| ASan + UBSan | 24/24 |
| TSan | 24/24 |
| `test_server` repetido | 30/30 |
| `test_server` y `test_executor` con TSan, 20 repeticiones | sin carreras |
| `stress_clients.sh` normal | 42/42 |
| `stress_clients.sh` con TSan | 42/42, sin reportes |

La carga con TSan también se ejecutó con el script de estrés para cubrir el servidor
completo, no solo las suites unitarias.

# 9. Demostración reproducible

La demostración completa se puede hacer en menos de diez minutos en una máquina con
CMake, un compilador C++17 y Graphviz opcional. Los pasos siguientes usan un directorio
temporal para no mezclar datos de la demo con otros archivos.

## 9.1 Compilación limpia y pruebas

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

Resultado esperado: `100% tests passed, 0 tests failed out of 24`.

## 9.2 Poblado y servidor

```bash
rm -rf /tmp/eda-demo
mkdir -p /tmp/eda-demo
./build/db_seed --data-dir /tmp/eda-demo --rows 1000 --reset
./build/db_server --port 5432 --data-dir /tmp/eda-demo
```

El servidor imprime el preflight de `estudiantes`, `cursos` y `matriculas`, y queda
escuchando en `0.0.0.0:5432`. En otra terminal se abre el cliente:

```bash
./build/db_client --host 127.0.0.1 --port 5432
```

Consultas sugeridas para la demo:

```sql
SELECT * FROM estudiantes WHERE id = 7;
SELECT id, nombre FROM estudiantes WHERE nombre = 'Est7';
SELECT titulo FROM cursos WHERE id = 3;
SELECT * FROM cursos WHERE id = 1001;
SELECT nope FROM estudiantes;
SELECT id FROM cursos WHERE id = 1;
```

La primera consulta usa el índice por clave; la segunda hace full scan; la cuarta
devuelve 0 filas; la quinta produce un error semántico y la sexta demuestra que la
conexión sigue viva después del error.

## 9.3 Cinco clientes y cierre abrupto

Abrir cinco terminales y ejecutar en cada una:

```bash
./build/db_client --host 127.0.0.1 --port 5432
```

Mientras los clientes 1 a 4 consultan, en el cliente 5 se puede lanzar una consulta
inválida y luego una válida. Para el cierre abrupto, se puede matar el proceso de un
cliente desde otra terminal:

```bash
pkill -9 -f 'db_client --host 127.0.0.1 --port 5432'
```

Los demás clientes y el servidor deben seguir funcionando. La forma automatizada y
reproducible de esta prueba es:

```bash
./scripts/stress_clients.sh
```

Para conservar los datos y los logs de la carga:

```bash
./scripts/stress_clients.sh --keep
```

## 9.4 TSan y parada

```bash
cmake -S . -B build-tsan -DEDA_ENABLE_TSAN=ON
cmake --build build-tsan -j"$(nproc)"
ctest --test-dir build-tsan --output-on-failure
```

El servidor se detiene con `Ctrl+C` o con `SIGTERM`; ambos casos hacen `shutdown` de los
clientes y `join` de los workers. La demo puede cerrarse con `Ctrl+C` en la terminal del
servidor.

# 10. Limitaciones y trabajo futuro

## 10.1 Limitaciones actuales

- Solo se ejecutan `SELECT`; no hay escrituras ni transacciones.
- El `WHERE` no incluye `NOT`, `NULL`, `JOIN`, subconsultas ni agregaciones.
- El índice se usa para igualdad exacta sobre la clave entera, no para rangos ni para
  otras columnas.
- El ejecutor materializa todas las tuplas del scan en memoria antes de filtrar.
- El servidor usa un hilo por conexión, sin pool, sin límite de conexiones y sin timeout
  de sesión.
- No hay autenticación, cifrado TLS ni control de acceso.
- No hay recuperación ante caída del proceso ni escritura concurrente.

## 10.2 Líneas de trabajo futuro

- Streaming de resultados y paginación para tablas grandes.
- Pool de hilos con límite y timeout de clientes.
- Índices secundarios y búsquedas por rango.
- `JOIN`, agregaciones, `ORDER BY` y `LIMIT`.
- Transacciones, WAL y control de concurrencia para escrituras.
- Autenticación, TLS y auditoría.
- Métricas de servidor y pruebas de carga más largas.

# 11. Conclusiones

La integración logra un flujo completo desde el texto SQL hasta la respuesta TCP. El
diseño de concurrencia se apoya en una regla simple y verificable: todo lo que tiene
estado mutable de lectura se crea por consulta; lo que se comparte es inmutable. Esa
regla evita carreras en `PageManager`, en el B+ tree y en el parser sin necesidad de
bloqueos de lectura costosos.

El protocolo con longitud explícita, los límites de trama y el manejo de lectura parcial
resuelven el problema práctico de TCP como flujo de bytes. La separación de estados de
error permite distinguir fallos de compilación, de ejecución y de servidor, y el
aislamiento por worker evita que un cliente con errores o una desconexión abrupta afecte
a los demás.

Las pruebas automatizadas y la carga con cinco clientes respaldan el comportamiento
esperado: 24 suites verdes, 42 comprobaciones de estrés, TSan limpio y evidencias
reproducibles. El resultado cumple el objetivo del trabajo final y deja un camino claro
para ampliar el motor hacia escrituras, transacciones y consultas más ricas.

# Apéndice A. Estructura del repositorio

```
src/
  storage/            paginas, heap, tuplas y valores
  index/              B+ tree y utilidades del arbol
  lexer/              tokens y analisis lexico
  parser_ll1/         gramatica, tabla LL(1) y parser
  semantic_analyzer/  catalogo, AST, analisis semantico y pipeline
  execution_engine/   evaluador, scanner, executor, formatter y seeder
  network/            protocolo, servidor, cliente y query_service
  bench/              generacion de datos y benchmark de la Fase 1
tests/                suites y harness propio
scripts/              benchmark y stress_clients.sh
docs/                 plan, protocolo, figuras y evidencias
```

# Apéndice B. Comandos de verificación

```bash
# Build normal y pruebas
cmake -S . -B build
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure

# Build con TSan
cmake -S . -B build-tsan -DEDA_ENABLE_TSAN=ON
cmake --build build-tsan -j"$(nproc)"
ctest --test-dir build-tsan --output-on-failure

# Poblado y carga concurrente
./build/db_seed --data-dir /tmp/eda-demo --rows 1000 --reset
./scripts/stress_clients.sh --no-build

# Diagrama de arquitectura
dot -Tpng docs/figures/arquitectura_final.dot -o docs/figures/arquitectura_final.png
```
