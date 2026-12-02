#!/bin/sh
#
# signals_test.sh - cierre ante señales (decisión 12) con bin/socks5d.
#
#   test/integration/signals_test.sh
#
# Una conexión que no envía nada queda en el handshake (plazo de 10 s), así que
# mantiene vivo al servidor durante toda la espera de CONFIG_SHUTDOWN_GRACE_MS (5 s).
#
# Puertos: SIG_TEST_SOCKS_PORT (por defecto 11191) y SIG_TEST_MNG_PORT (18191).

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SERVER="$ROOT/bin/socks5d"
SOCKS_PORT=${SIG_TEST_SOCKS_PORT:-11191}
MNG_PORT=${SIG_TEST_MNG_PORT:-18191}

export SOCKS5_ADMIN_USER=admin
export SOCKS5_ADMIN_PASS=s3cr3t

if [ ! -x "$SERVER" ]; then
    echo "falta $SERVER: compilar con make" >&2
    exit 2
fi

TMP=$(mktemp -d)
SERVER_PID=
NC_PID=
cleanup() {
    [ -n "$NC_PID" ] && kill "$NC_PID" 2>/dev/null
    [ -n "$SERVER_PID" ] && kill -s KILL "$SERVER_PID" 2>/dev/null
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM
cd "$TMP" || exit 2

FAILED=0
pass() { echo "OK    $1"; }
fail() { echo "FALLA $1"; FAILED=1; }

now_ms() { echo $(( $(date +%s%N) / 1000000 )); }

# Espera a que anuncie sus puertos: recién ahí tiene instalados los manejadores de
# señales (una señal anterior lo mataría, o se ignoraría si es SIGINT en segundo plano).
start_server() {
    : >"$TMP/server.err"
    "$SERVER" -p "$SOCKS_PORT" -P "$MNG_PORT" 2>"$TMP/server.err" &
    SERVER_PID=$!
    for _ in $(seq 50); do
        grep -q "administración en" "$TMP/server.err" && return
        kill -0 "$SERVER_PID" 2>/dev/null || break
        sleep 0.1
    done
    echo "no arrancó el servidor" >&2
    cat "$TMP/server.err" >&2
    exit 2
}

# idle_conn: abre una conexión que no envía nada; queda abierta hasta close_idle
idle_conn() {
    rm -f "$TMP/fifo"
    mkfifo "$TMP/fifo"
    nc 127.0.0.1 "$SOCKS_PORT" <"$TMP/fifo" >/dev/null 2>&1 &
    NC_PID=$!
    exec 3>"$TMP/fifo"
    sleep 0.3
}

close_idle() {
    kill "$NC_PID" 2>/dev/null
    wait "$NC_PID" 2>/dev/null
    NC_PID=
    exec 3>&-
}

# signal_server <señal>: envía la señal y empieza a medir
signal_server() {
    START=$(now_ms)
    kill -s "$1" "$SERVER_PID"
}

# wait_server: espera la salida (con un límite) y deja el código en RC y la demora en ELAPSED
wait_server() {
    ( sleep 15; kill -s KILL "$SERVER_PID" 2>/dev/null ) &
    WATCHDOG=$!
    wait "$SERVER_PID"
    RC=$?
    ELAPSED=$(( $(now_ms) - START ))
    kill "$WATCHDOG" 2>/dev/null
    SERVER_PID=
}

# check <nombre> <mínimo ms> <máximo ms>: salió con 0 dentro del intervalo
check() {
    if [ "$RC" -eq 0 ] && [ "$ELAPSED" -ge "$2" ] && [ "$ELAPSED" -le "$3" ]; then
        pass "$1 (${ELAPSED} ms)"
    else
        fail "$1 (código $RC, ${ELAPSED} ms; se esperaba 0 entre $2 y $3 ms)"
    fi
}

# served: el proxy atiende una conexión nueva. Con un saludo inválido la cierra enseguida;
# si no la acepta, nc espera hasta su plazo
served() {
    printf '\001' | timeout 1 nc 127.0.0.1 "$SOCKS_PORT" >/dev/null 2>&1
}

# ---- Sin conexiones: termina enseguida ----------------------------------------
start_server
signal_server TERM
wait_server
check "SIGTERM sin conexiones" 0 1000

start_server
signal_server INT
wait_server
check "SIGINT sin conexiones" 0 1000

# ---- Con una conexión: espera el plazo de gracia ------------------------------
start_server
idle_conn
if served; then pass "atiende antes de la señal"; else fail "atiende antes de la señal"; fi
signal_server TERM
sleep 0.3
if served; then fail "deja de aceptar tras la señal"; else pass "deja de aceptar tras la señal"; fi
wait_server
check "espera el plazo de gracia" 4500 6500
close_idle

# ---- Una segunda señal termina en el acto -------------------------------------
start_server
idle_conn
signal_server TERM
sleep 0.5
kill -s INT "$SERVER_PID"
wait_server
check "segunda señal" 400 1500
close_idle

# ---- Si la última conexión se va, no espera el resto del plazo -----------------
start_server
idle_conn
signal_server TERM
sleep 0.5
close_idle
wait_server
check "termina al irse la última conexión" 400 2000

# ---- SIGPIPE se ignora ----------------------------------------------------------
start_server
kill -s PIPE "$SERVER_PID"
sleep 0.2
if kill -0 "$SERVER_PID" 2>/dev/null; then pass "ignora SIGPIPE"; else fail "ignora SIGPIPE"; fi
signal_server TERM
wait_server

if [ "$FAILED" -eq 0 ]; then
    echo "PASA"
else
    echo "--- stderr del servidor:"
    cat "$TMP/server.err"
fi
exit "$FAILED"
