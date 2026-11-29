# TRABAJO FINAL: Motor de Ejecución SQL en Disco y Servidor Concurrente

**Escuela Profesional de Ciencias de la Computación**
**Curso:** Estructuras de Datos Avanzadas

| | |
|---|---|
| **Tema** | Integración Final Fase 1 y Fase 2 |
| **Puntaje** | 20 puntos |
| **Lenguaje** | C++ |
| **Modalidad** | Grupal |
| **Fecha de Entrega** | Miércoles, 9/dic |
| **Fecha de Exposición** | Viernes, 11/dic |

---

## 1. Introducción y Contexto General

El objetivo de este proyecto práctico es la construcción progresiva de un servidor de base de datos relacional concurrente para sentencias de tipo `SELECT`.

El presente trabajo corresponde a la etapa culminante del proyecto, integrando de extremo a extremo el **Compilador de Consultas** (Lexer, Parser LL(1) y Analizador Semántico) con el **Motor de Almacenamiento en Disco** desarrollado durante la Fase 1, todo ello expuesto bajo una arquitectura **Cliente–Servidor concurrente** mediante sockets TCP y multihilo.

En este trabajo se omite la fase de optimización heurística: el servidor ejecutará directamente el Árbol de Sintaxis Abstracta (AST) tipado sobre los archivos de datos reales almacenados en disco para recuperar, filtrar y proyectar las tuplas solicitadas simultáneamente por múltiples clientes remotos.

## 2. Objetivo del Trabajo

Diseñar e implementar en C++ el **Motor de Ejecución (Execution Engine)** capaz de interpretar directamente el AST decorado, acceder de forma segura ante concurrencia (*thread-safe*) a los registros almacenados en disco (mediante recorrido secuencial o índices de la Fase 1), evaluar las expresiones de filtrado (`WHERE`) y proyección (`SELECT`) sobre cada tupla, y despachar los resultados hacia múltiples programas cliente conectados simultáneamente a través de red TCP.

## 3. Planteamiento Técnico

Cada conexión entrante será atendida de manera independiente y concurrente, ejecutando el siguiente pipeline por hilo de trabajo (*worker thread*):

```
Cliente_i (TCP) --Hilo i--> Lexer → Parser → Semántico --Sync--> Ejecutor en Disco → Respuesta_i (TCP)
```

### 3.1. Integración con el Almacenamiento en Disco y Sincronización (Fase 1)

El motor de ejecución utilizará los metadatos del `CatalogManager` (nombre de archivo físico, posición ordinal y tipo de dato de cada columna) para leer y deserializar los registros almacenados en disco en un entorno multihilo:

- **Acceso Secuencial (SeqScan):** Lectura bloque por bloque o registro por registro desde el archivo de datos de la tabla especificada en la cláusula `FROM`. Cada hilo debe mantener su propio cursor de lectura o descriptor independiente para evitar condiciones de carrera sobre el puntero de archivo (`seekg`/`read`).
- **Acceso Indexado Directo:** Si la cláusula `WHERE` consiste en una búsqueda exacta o de rango sobre una columna que cuenta con un índice implementado en la Fase 1 (Árbol B+ o Hash Extensible), el ejecutor podrá consultar directamente dicho índice para recuperar los punteros (offsets o IDs de página) hacia las tuplas en disco.
- **Control de Concurrencia en Disco y Catálogo:** Dado que las operaciones son de solo lectura (`SELECT`), se deberá garantizar acceso concurrente seguro mediante primitivas de C++ (`std::shared_mutex`, `std::mutex` o instancias de flujo de lectura por consulta) evitando corrupción de búferes compartidos o bloqueos innecesarios entre lectores.
- **Deserialización de Tuplas:** Conversión de los bytes leídos desde disco hacia una estructura en memoria (`Tuple` o `Record`) respetando los tipos soportados por el catálogo (`INT`, `FLOAT`, `VARCHAR`, `BOOLEAN`).

### 3.2. Evaluación Directa del AST en Ejecución

Para cada tupla recuperada desde el almacenamiento en disco, el motor ejecutará de forma aislada en el contexto del hilo cliente dos operaciones directamente sobre los nodos del AST generado:

1. **Evaluación de Filtro (`WHERE`):** Recorrido recursivo (postorden) del subárbol de expresiones booleanas (`BinaryExprNode`, `ColumnNode`, `LiteralNode`), sustituyendo cada referencia a columna por su valor en la tupla actual y evaluando las comparaciones relacionales (`=`, `<>`, `<`, `>`, `<=`, `>=`) y operadores lógicos (`AND`, `OR`) hasta obtener un resultado booleano.
2. **Proyección de Resultados (`SELECT`):** Si la tupla satisface la condición del `WHERE` (o si la consulta no posee cláusula `WHERE`), se extraen únicamente los atributos indicados en la lista de proyección del AST (ya expandida en caso de `SELECT *`).

### 3.3. Arquitectura Cliente–Servidor Concurrente y Protocolo

El sistema deberá dividirse en **dos ejecutables independientes** comunicados mediante sockets TCP:

- **Proceso Servidor Concurrente (`db_server`):** Inicializa el `CatalogManager`, abre un socket de escucha en un puerto configurable (por ejemplo, 5432) y despacha cada conexión entrante mediante un esquema hilo por cliente (`std::thread`) o un pool de hilos (*Thread Pool*). Cada hilo recibe sentencias SQL de su cliente asignado, ejecuta el pipeline de compilación y disco sin bloquear a otros clientes, y retorna la respuesta formateada.
- **Proceso Cliente (`db_client`):** Consola interactiva (REPL) que se conecta mediante IP y puerto al servidor, permite al usuario redactar consultas terminadas en punto y coma (`;`), y renderiza en pantalla las tablas de resultados o los mensajes de error recibidos.
- **Protocolo de Mensajería:** El equipo definirá un protocolo sencillo sobre TCP (basado en longitud de mensaje o delimitadores de fin de trama como `<EOF>`) que distinga claramente entre respuestas exitosas (`OK`) y errores léxicos, sintácticos o semánticos (`ERROR`), soportando lectura fragmentada en red.

## 4. Componentes Principales

La solución en C++ deberá estructurarse en los siguientes componentes modulares:

- **Adaptador de Almacenamiento Thread-Safe (`StorageEngine` / `TableScanner`):** Interfaz que abstrae la lectura física de registros desde los archivos de disco de la Fase 1 y entrega tuplas deserializadas al ejecutor, garantizando aislamiento de cursores entre hilos simultáneos.
- **Evaluador de Expresiones (`ExpressionEvaluator`):** Componente sin estado compartido (*stateless*) encargado de evaluar recursivamente los nodos de expresión del AST contra los valores de una tupla en memoria, manejando promociones numéricas (`INT` a `FLOAT`).
- **Motor de Ejecución (`QueryExecutor`):** Orquestador instanciado por consulta o por sesión que coordina el escaneo de la tabla, invoca al evaluador de filtros, construye el conjunto de resultados proyectados y mide el tiempo de ejecución en milisegundos.
- **Módulo de Red Concurrente (`TCPServer` y `TCPClient`):** Capa de comunicación por sockets TCP que gestiona múltiples conexiones entrantes concurrentes mediante hilos (`std::thread` o Thread Pool), serializa peticiones SQL y transmite las tablas de resultados o reportes de error hacia cada cliente.

### 4.1. Requisitos Funcionales

El sistema integrado deberá cumplir con los siguientes puntos:

1. Integrar los módulos del proyecto (`/lexer`, `/parser_ll1`, `/semantic_analyzer`, `/execution_engine` y `/network`).
2. Ejecutar consultas reales sobre archivos de datos poblados previamente con al menos **1,000 registros por tabla**.
3. Soportar la conexión y ejecución simultánea de al menos **5 clientes** (`db_client`) consultando la misma o distintas tablas sin corrupción de datos, condiciones de carrera (*data races*) ni interbloqueos (*deadlocks*).
4. Mostrar en cada cliente los resultados tabulados, el total de filas recuperadas y el tiempo de respuesta individual.
5. Aislar fallos por sesión: mantener el servidor y al resto de clientes activos ante consultas con errores léxicos, sintácticos o semánticos, o ante desconexiones abruptas de cualquiera de los clientes conectados, liberando adecuadamente los recursos del hilo finalizado.

## 5. Especificación de Entregables

Para completar satisfactoriamente el trabajo final, los equipos deberán presentar los siguientes entregables:

| Entregable | Componentes clave | Criterio de aceptación |
|---|---|---|
| **1. Integración Disco-Catálogo** | Adaptador thread-safe de lectura de archivos de la Fase 1 y deserializador. | Recupera y reconstruye correctamente los tipos desde disco bajo lecturas concurrentes. |
| **2. Evaluador y Ejecutor AST** | Código en C++ del evaluador de expresiones `WHERE` y proyector `SELECT`. | Filtra y proyecta tuplas reales directamente a partir del AST tipado de la Práctica 6. |
| **3. Servidor Concurrente TCP** | Ejecutables `db_server` (multihilo) y `db_client` con protocolo TCP. | Atiende múltiples clientes simultáneos sin corrupción, maneja errores y libera hilos. |
| **4. Pruebas de Carga y Concurrencia** | Dataset poblado (≥ 1,000 registros) y batería de pruebas concurrentes. | Demuestra exactitud en resultados y estabilidad ante múltiples sesiones paralelas. |
| **5. Informe Final y Repositorio** | Documento técnico de arquitectura integral y código fuente completo. | Código ordenado en GitHub e informe PDF subido al aula virtual en plazo. |
| **6. Exposición y Demo en Vivo** | Sustentación grupal con compilación y ejecución en tiempo real. | Todos los integrantes sustentan su módulo y superan las pruebas en vivo del docente. |

## 6. Pruebas y Validación

Cada equipo deberá poblar sus tablas en disco (**mínimo 3 tablas con al menos 1,000 registros cada una**) y evidenciar desde múltiples instancias del cliente (`db_client`) conectadas simultáneamente al servidor (`db_server`):

1. **Proyección completa y parcial:** Consultas con `SELECT *` y con subconjuntos de columnas específicas.
2. **Filtros simples y compuestos:** Consultas con cláusula `WHERE` combinando operadores relacionales (`=`, `<>`, `<`, `>`, `<=`, `>=`) y lógicos (`AND`, `OR`) sobre distintos tipos de datos.
3. **Consultas sin coincidencias:** Filtros válidos que retornen 0 filas sin generar errores de ejecución ni cortar la conexión.
4. **Consultas concurrentes sobre la misma tabla:** Ejecución simultánea desde al menos 3 a 5 terminales de cliente consultando la misma tabla en disco, verificando que los resultados retornados a cada cliente correspondan exactamente a su propia consulta sin mezcla de tramas ni corrupción.
5. **Aislamiento de errores y desconexiones abruptas:** Envío de consultas inválidas (léxicas, sintácticas o semánticas) y cierre forzado (Ctrl+C) en un cliente mientras otros clientes continúan ejecutando consultas normalmente.

## 7. Entrega en GitHub, Informe y Exposición Final

- **Repositorio e Informe PDF:** Toda la solución deberá consolidarse en el repositorio de GitHub del grupo, incorporando las carpetas `/execution_engine` y `/network` junto con los ejecutables `db_server` y `db_client` (compilados con soporte de hilos, ej. `-pthread`). El Informe Final en PDF (incluyendo diagrama de arquitectura cliente-servidor multihilo, estrategia de sincronización de acceso a disco, descripción del protocolo de comunicación y capturas de ejecución concurrente) deberá adjuntarse tanto en el repositorio como en la plataforma del curso.
- **Exposición y Sustentación Obligatoria:** El proyecto final requiere una exposición oral y demostración técnica en vivo ante el docente en la fecha programada. La asistencia y participación de todos los integrantes del grupo es obligatoria. Durante la sesión:
  1. El equipo compilará el proyecto desde cero y levantará el servidor (`db_server`) junto con múltiples instancias de `db_client`.
  2. Se ejecutarán en tiempo real consultas SQL (incluyendo pruebas de concurrencia y manejo de errores).
  3. Cada integrante responderá preguntas técnicas individuales.

  > **Nota:** La calificación individual podrá ajustarse según el dominio demostrado durante la sustentación oral.

## 8. Rúbrica de Calificación

La evaluación se realizará sobre una escala de 0 a 20 puntos, distribuida según los siguientes criterios:

| Criterio | Descripción del desempeño | Puntaje |
|---|---|---|
| **Integración con Disco y Thread-Safety** | Lectura segura y concurrente de archivos de la Fase 1, deserialización según catálogo e integración opcional de índices. | 4.0 pts |
| **Motor de Ejecución y Evaluador AST** | Evaluación exacta de expresiones `WHERE` (relacionales y lógicas), proyección `SELECT` y fidelidad de resultados. | 4.0 pts |
| **Servidor Concurrente TCP y Pruebas** | Atención simultánea de múltiples clientes (`std::thread` / Thread Pool), aislamiento de fallos y pruebas con ≥ 1,000 registros. | 5.0 pts |
| **Informe Final PDF y Repositorio** | Documentación clara de la arquitectura concurrente, estrategia de sincronización, evidencias de ejecución y orden en GitHub. | 3.0 pts |
| **Exposición y Demo en Vivo** | Compilación y ejecución en tiempo real sin fallos, respuesta a consultas del docente y dominio técnico individual de cada integrante. | 4.0 pts |
| **Calificación Total** | | **20.0 pts** |
