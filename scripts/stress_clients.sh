#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
ROWS=1000
KEEP=0
SKIP_BUILD=0
CLIENT_TIMEOUT=30

usage() {
    cat <<'EOF'
uso: scripts/stress_clients.sh [--build-dir <dir>] [--rows <n>] [--keep] [--no-build]

  --build-dir  directorio de compilacion (default: build)
  --rows       filas por tabla; minimo 10 (default: 1000)
  --keep       conserva data/, logs y respuestas al terminar
  --no-build   no ejecuta cmake --build

El script puebla un directorio temporal, levanta db_server en un puerto efimero,
lanza 5 db_client concurrentes con consultas exitosas y errores, comprueba el
resultado de cada cliente y simula un cierre abrupto. Sale con 0 solo si todas
las comprobaciones pasan.
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir)
            BUILD_DIR="${2:?falta el valor de --build-dir}"
            shift 2
            ;;
        --rows)
            ROWS="${2:?falta el valor de --rows}"
            shift 2
            ;;
        --keep)
            KEEP=1
            shift
            ;;
        --no-build)
            SKIP_BUILD=1
            shift
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "argumento desconocido: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if ! [[ "$ROWS" =~ ^[0-9]+$ ]] || (( ROWS < 10 )); then
    echo "--rows debe ser un entero mayor o igual a 10" >&2
    exit 2
fi

if [[ "$BUILD_DIR" != /* ]]; then
    BUILD_DIR="$ROOT/$BUILD_DIR"
fi

if (( SKIP_BUILD == 0 )); then
    if [[ ! -f "$BUILD_DIR/CMakeCache.txt" ]]; then
        cmake -S "$ROOT" -B "$BUILD_DIR" >/dev/null
    fi
    cmake --build "$BUILD_DIR" --target db_seed db_server db_client >/dev/null
fi

for binary in db_seed db_server db_client; do
    if [[ ! -x "$BUILD_DIR/$binary" ]]; then
        echo "falta el ejecutable $BUILD_DIR/$binary; compila primero o quita --no-build" >&2
        exit 2
    fi
done

WORK="$(mktemp -d "${TMPDIR:-/tmp}/eda_stress.XXXXXX")"
SERVER_PID=""
WRITER_PID=""
CLIENT_PID=""

cleanup() {
    if [[ -n "$CLIENT_PID" ]] && kill -0 "$CLIENT_PID" 2>/dev/null; then
        kill -KILL "$CLIENT_PID" 2>/dev/null || true
        wait "$CLIENT_PID" 2>/dev/null || true
    fi
    if [[ -n "$WRITER_PID" ]] && kill -0 "$WRITER_PID" 2>/dev/null; then
        kill -TERM "$WRITER_PID" 2>/dev/null || true
        wait "$WRITER_PID" 2>/dev/null || true
    fi
    if [[ -n "$SERVER_PID" ]] && kill -0 "$SERVER_PID" 2>/dev/null; then
        kill -TERM "$SERVER_PID" 2>/dev/null || true
        for _ in $(seq 1 50); do
            kill -0 "$SERVER_PID" 2>/dev/null || break
            sleep 0.05
        done
        kill -KILL "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    if (( KEEP == 1 )); then
        echo "Artefactos conservados en: $WORK"
    else
        rm -rf "$WORK"
    fi
}
trap cleanup EXIT
trap 'exit 130' INT TERM

PASSED=0
FAILED=0

pass() {
    PASSED=$((PASSED + 1))
    printf '[OK]   %s\n' "$1"
}

fail() {
    FAILED=$((FAILED + 1))
    printf '[FAIL] %s\n' "$1"
}

check_contains() {
    local label=$1
    local file=$2
    local pattern=$3
    if grep -Fq -- "$pattern" "$file"; then
        pass "$label"
    else
        fail "$label (no aparece '$pattern' en ${file#"$WORK"/})"
    fi
}

check_absent() {
    local label=$1
    local file=$2
    local pattern=$3
    if grep -Fq -- "$pattern" "$file"; then
        fail "$label (aparece '$pattern' en ${file#"$WORK"/})"
    else
        pass "$label"
    fi
}

check_count() {
    local label=$1
    local file=$2
    local pattern=$3
    local expected=$4
    local actual
    actual=$(grep -Fc -- "$pattern" "$file" || true)
    if [[ "$actual" -eq "$expected" ]]; then
        pass "$label"
    else
        fail "$label (esperado $expected, obtenido $actual en ${file#"$WORK"/})"
    fi
}

if ! "$BUILD_DIR/db_seed" --data-dir "$WORK" --rows "$ROWS" --reset \
        >"$WORK/seed.log" 2>&1; then
    cat "$WORK/seed.log" >&2
    echo "no se pudieron poblar los datos" >&2
    exit 1
fi
pass "se pueblan $ROWS filas por tabla"

"$BUILD_DIR/db_server" --port 0 --data-dir "$WORK" >"$WORK/server.log" 2>&1 &
SERVER_PID=$!

PORT=""
for _ in $(seq 1 100); do
    if grep -Fq "escuchando en" "$WORK/server.log"; then
        PORT=$(sed -n 's/.*escuchando en [^:]*:\([0-9][0-9]*\).*/\1/p' "$WORK/server.log" | tail -n 1)
        [[ -n "$PORT" ]] && break
    fi
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        break
    fi
    sleep 0.05
done
if [[ -z "$PORT" ]]; then
    cat "$WORK/server.log" >&2
    echo "db_server no informo un puerto" >&2
    exit 1
fi
pass "db_server escucha en el puerto efimero $PORT"

ZERO_ID=$((ROWS + 1))
ACTIVE_ROWS=$(( (ROWS + 1) / 2 ))

for id in 1 2 3 4 5; do
    echo "SELECT nombre FROM estudiantes WHERE id = $id;"
done >"$WORK/queries_0.sql"

cat >"$WORK/queries_1.sql" <<'EOF'
SELECT @ FROM estudiantes;
SELECT nombre FROM estudiantes WHERE id = 2;
SELECT FROM estudiantes;
SELECT titulo FROM cursos WHERE id = 1;
SELECT nope FROM estudiantes;
SELECT nombre FROM estudiantes WHERE id = 3;
EOF

cat >"$WORK/queries_2.sql" <<EOF
SELECT id FROM estudiantes WHERE activo;
SELECT id FROM estudiantes WHERE id = $ZERO_ID;
EOF

cat >"$WORK/queries_3.sql" <<'EOF'
SELECT titulo FROM cursos WHERE id = 3;
SELECT estudiante_id, curso_id FROM matriculas WHERE id = 4;
SELECT nombre FROM estudiantes WHERE id = 7;
EOF

for id in 6 7 8 9 10; do
    echo "SELECT nombre FROM estudiantes WHERE id = $id;"
done >"$WORK/queries_4.sql"

PIDS=()
for index in 0 1 2 3 4; do
    timeout "$CLIENT_TIMEOUT" "$BUILD_DIR/db_client" --host 127.0.0.1 --port "$PORT" \
        <"$WORK/queries_$index.sql" >"$WORK/client_$index.log" 2>&1 &
    PIDS+=("$!")
done

CLIENT_STATUS=0
for pid in "${PIDS[@]}"; do
    if ! wait "$pid"; then
        CLIENT_STATUS=1
    fi
done
if (( CLIENT_STATUS == 0 )); then
    pass "los 5 clientes terminan correctamente"
else
    fail "al menos un cliente termino con error"
fi

check_count "cliente 0 recibe 5 respuestas con filas y tiempo" \
    "$WORK/client_0.log" "filas=1 tiempo_ms=" 5
for id in 1 2 3 4 5; do
    check_contains "cliente 0 recibe Est$id" "$WORK/client_0.log" "Est$id"
done
check_absent "cliente 0 no mezcla resultados de cursos" \
    "$WORK/client_0.log" "Curso3"
check_absent "cliente 0 no mezcla resultados del otro bloque" \
    "$WORK/client_0.log" "Est6"

check_count "cliente 1 recibe error lexico" \
    "$WORK/client_1.log" "ERROR [LEXICO]" 1
check_count "cliente 1 recibe error sintactico" \
    "$WORK/client_1.log" "ERROR [SINTACTICO]" 1
check_count "cliente 1 recibe error semantico" \
    "$WORK/client_1.log" "ERROR [SEMANTICO]" 1
check_count "cliente 1 sigue vivo y recibe 3 respuestas validas" \
    "$WORK/client_1.log" "filas=1 tiempo_ms=" 3
check_contains "cliente 1 recibe Est2" "$WORK/client_1.log" "Est2"
check_contains "cliente 1 recibe Curso1" "$WORK/client_1.log" "Curso1"
check_contains "cliente 1 recibe Est3" "$WORK/client_1.log" "Est3"
check_absent "cliente 1 no mezcla cursos ajenos" \
    "$WORK/client_1.log" "Curso3"

check_count "cliente 2 obtiene $ACTIVE_ROWS filas en el scan" \
    "$WORK/client_2.log" "filas=$ACTIVE_ROWS tiempo_ms=" 1
check_count "cliente 2 obtiene cero filas" \
    "$WORK/client_2.log" "filas=0 tiempo_ms=" 1
check_absent "cliente 2 no mezcla resultados ajenos" \
    "$WORK/client_2.log" "Est2"
check_absent "cliente 2 no mezcla cursos ajenos" \
    "$WORK/client_2.log" "Curso3"

check_count "cliente 3 recibe 3 respuestas con filas y tiempo" \
    "$WORK/client_3.log" "filas=1 tiempo_ms=" 3
check_contains "cliente 3 recibe Curso3" "$WORK/client_3.log" "Curso3"
check_contains "cliente 3 recibe Est7" "$WORK/client_3.log" "Est7"
check_absent "cliente 3 no mezcla resultados ajenos" \
    "$WORK/client_3.log" "Est1"
check_absent "cliente 3 no mezcla cursos ajenos" \
    "$WORK/client_3.log" "Curso1"

check_count "cliente 4 recibe 5 respuestas con filas y tiempo" \
    "$WORK/client_4.log" "filas=1 tiempo_ms=" 5
for id in 6 7 8 9 10; do
    check_contains "cliente 4 recibe Est$id" "$WORK/client_4.log" "Est$id"
done
check_absent "cliente 4 no mezcla resultados ajenos" \
    "$WORK/client_4.log" "Est2"
check_absent "cliente 4 no mezcla cursos ajenos" \
    "$WORK/client_4.log" "Curso3"

ABRUPT_FIFO="$WORK/abrupt.fifo"
if mkfifo "$ABRUPT_FIFO"; then
    sleep 10 >"$ABRUPT_FIFO" &
    WRITER_PID=$!
    "$BUILD_DIR/db_client" --host 127.0.0.1 --port "$PORT" \
        <"$ABRUPT_FIFO" >"$WORK/abrupt.log" 2>&1 &
    CLIENT_PID=$!

    CONNECTED=0
    for _ in $(seq 1 100); do
        if grep -Fq "Conectado a" "$WORK/abrupt.log"; then
            CONNECTED=1
            break
        fi
        if ! kill -0 "$CLIENT_PID" 2>/dev/null; then
            break
        fi
        sleep 0.02
    done

    if (( CONNECTED == 1 )) && kill -0 "$CLIENT_PID" 2>/dev/null; then
        kill -KILL "$CLIENT_PID" 2>/dev/null || true
        wait "$CLIENT_PID" 2>/dev/null || true
        CLIENT_PID=""
        pass "se simula un cierre abrupto de cliente"
    else
        fail "el cliente de cierre abrupto no llego a conectarse"
    fi

    if [[ -n "$WRITER_PID" ]] && kill -0 "$WRITER_PID" 2>/dev/null; then
        kill -TERM "$WRITER_PID" 2>/dev/null || true
        wait "$WRITER_PID" 2>/dev/null || true
    fi
    WRITER_PID=""
    rm -f "$ABRUPT_FIFO"
else
    fail "no se pudo crear el FIFO para el cierre abrupto"
fi

sleep 0.1
if kill -0 "$SERVER_PID" 2>/dev/null; then
    pass "el servidor sigue vivo tras el cierre abrupto"
else
    fail "el servidor termino tras el cierre abrupto"
fi

if printf 'SELECT nombre FROM estudiantes WHERE id = 1;\n' |
        timeout "$CLIENT_TIMEOUT" "$BUILD_DIR/db_client" --host 127.0.0.1 --port "$PORT" \
            >"$WORK/final.log" 2>&1; then
    check_contains "el servidor atiende una consulta final" \
        "$WORK/final.log" "filas=1 tiempo_ms="
    check_contains "la consulta final trae Est1" "$WORK/final.log" "Est1"
else
    fail "el servidor no atendio la consulta final"
fi

if kill -TERM "$SERVER_PID" 2>/dev/null; then
    wait "$SERVER_PID" 2>/dev/null || true
    SERVER_PID=""
    pass "db_server se detiene con SIGTERM"
else
    fail "no se pudo detener db_server con SIGTERM"
fi

TSAN_LOG=""
for log in "$WORK"/*.log; do
    if grep -Fq "ThreadSanitizer" "$log"; then
        TSAN_LOG="$log"
        break
    fi
done
if [[ -z "$TSAN_LOG" ]]; then
    pass "sin reportes de ThreadSanitizer"
else
    fail "ThreadSanitizer reporto un problema en ${TSAN_LOG#"$WORK"/}"
fi

printf '\nResumen: %d OK, %d FAIL\n' "$PASSED" "$FAILED"
if (( FAILED > 0 )); then
    KEEP=1
    exit 1
fi
exit 0
