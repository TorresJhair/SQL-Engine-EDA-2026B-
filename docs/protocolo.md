# Protocolo TCP entre db_client y db_server

El cliente y el servidor intercambian **una trama por sentencia SQL** sobre TCP. TCP es un
flujo de bytes: no conserva los límites de escritura, así que ambos extremos leen hasta
completar el tamaño declarado en la cabecera. No se usan delimitadores como `\n` para la
trama.

## Petición

```
+----------------+---------------------------+
| len: u32 BE    | sql: len bytes (UTF-8)    |
+----------------+---------------------------+
```

- `len` es el número de bytes de SQL, **big-endian**.
- `len == 0` es inválido.
- `len > 1 048 576` (1 MiB) es inválido; el servidor no reserva memoria para una cabecera
  corrupta.
- El `;` final es parte del texto SQL; el parser ya lo acepta. Una conexión puede enviar
  varias peticiones seguidas.

## Respuesta

```
+------------+----------------+---------------------------+
| status: u8 | len: u32 BE    | payload: len bytes        |
+------------+----------------+---------------------------+
```

| `status` | Significado |
|---:|---|
| 0 | `OK` |
| 1 | error léxico |
| 2 | error sintáctico |
| 3 | error semántico |
| 4 | error de ejecución |
| 5 | error interno |

### Payload OK

`CREATE DATABASE`, `CREATE TABLE`, `USE`, `INSERT` y `DELETE` responden con el mismo resumen
y sin tabla: `filas=0`, `filas=1` para un `INSERT` y la cantidad de filas borradas para un
`DELETE`.

La primera línea tiene siempre el resumen:

```
filas=<n> tiempo_ms=<t>
```

Después viene la tabla tabulada por ` | `, con encabezados y una línea de guiones:

```
filas=2 tiempo_ms=0.412
id | nombre
---+-------
7  | Est7
8  | Est8
```

`tiempo_ms` es el tiempo medido por el servidor (scan/índice, filtro y proyección; no
incluye red). El cliente mide aparte su RTT e imprime `[cliente] RTT=... ms`.

### Payload ERROR

```
linea L, columna C: mensaje
```

- Los errores de compilación usan la posición real del lexer/parser/semántico.
- Los errores de ejecución (por ejemplo, división por cero) usan `linea 0, columna 0`
  porque no pertenecen a un token concreto.
- Un error no cierra la conexión: el cliente puede enviar otra sentencia por la misma
  conexión.

Ejemplo:

```
linea 1, columna 8: la columna 'nope' no pertenece a la tabla 'estudiantes'
```

## Límites y errores de trama

- `len == 0`, `len > 1 MiB` o una cabecera que no coincide con el número de bytes
  recibidos hacen que el servidor cierre esa conexión; no hay forma segura de
  resincronizar un flujo binario después de una longitud inválida.
- La respuesta tiene un límite de implementación de 64 MiB para que un cliente no reserve
  memoria arbitraria ante una cabecera manipulada. Un `SELECT` normal sobre las tablas del
  trabajo queda muy por debajo.
- `send`/`recv` parciales y `EINTR` se manejan en bucle. `SIGPIPE` se ignora y `send` usa
  `MSG_NOSIGNAL` cuando está disponible.

## Ciclo de vida

1. `db_server` carga el catálogo y hace preflight de cada tabla: el heap debe existir y
   abrir con el `page-size`; el índice es opcional (si falta, está vacío o es inválido, se
   usa full scan).
2. `TCPServer` hace `socket`, `SO_REUSEADDR`, `bind`, `listen` y `accept`.
3. Cada conexión aceptada se atiende en su propio `std::thread`.
4. Cada consulta se compila con `compileSelect()` y se ejecuta con un `QueryExecutor`
   nuevo. El `TableScanner`/`PageManager` es de ese hilo/consulta; el catálogo es
   inmutable y se comparte en solo lectura.
5. Al desconectarse el cliente, el worker termina y libera su socket. `stop()` hace
   `shutdown` de los clientes activos y `serve()` hace `join` de los workers antes de
   salir.

## Concurrencia

El protocolo está pensado para varias conexiones simultáneas. Cada conexión tiene su
propio socket y su propio hilo en el servidor, y cada consulta crea su propio
`TableScanner`/`PageManager`. Por eso dos clientes pueden consultar la misma tabla o
tablas distintas sin compartir cursores ni buffers.

El único estado compartido es `DatabaseManager` (`src/execution_engine/database_manager.*`):
el catálogo de cada base y un `shared_mutex` por tabla. Los locks se toman siempre en el
orden catálogo → tabla, y antes de abrir los archivos:

| Sentencia | Catálogo | Tabla |
|---|---|---|
| `SELECT` | compartido | compartido (varios lectores a la vez) |
| `INSERT` | compartido | exclusivo (un escritor; los lectores esperan y ven la fila completa) |
| `DELETE` | compartido | exclusivo (borra todas sus filas antes de soltarlo: nadie ve un DELETE a medias) |
| `CREATE TABLE` | exclusivo | — |

El lock de tabla es **justo** (`TableLock`): `std::shared_mutex` en glibc prefiere a los
lectores, así que con SELECT continuos un escritor podría no entrar nunca. Un torniquete hace
que el escritor que espera bloquee a los lectores nuevos: entra en cuanto salen los que ya
estaban.

Cada conexión guarda su base activa (`USE`). Una conexión nueva arranca en la base raíz
(`--data-dir`).

La prueba automatizada `./scripts/stress_clients.sh` lanza cinco clientes, intercala
errores y valida que cada uno reciba exactamente sus tramas. La suite `test_server`
también cubre cinco clientes, misma tabla, tablas distintas, cero filas y cierre abrupto.

## Uso

```bash
./build/db_seed --data-dir . --rows 1000 --reset
./build/db_server --port 5432 --data-dir .
./build/db_client --host 127.0.0.1 --port 5432
```

El servidor imprime las tablas verificadas y el puerto real. `--port 0` permite elegir un
puerto efímero (útil en tests); `db_server` imprime el puerto asignado. El cliente acumula
líneas hasta un `;` (respetando literales entre comillas) y envía la sentencia.
