#!/bin/sh
#
# mng_test.sh - prueba de integración del servidor y el cliente de administración.
#
# Levanta bin/socks5d en un directorio temporal (ahí quedan sus registros) y le
# habla con bin/client. Requiere haber compilado antes con `make`.
#
#   test/integration/mng_test.sh
#
# Puertos: MNG_TEST_PORT (por defecto 18181) y MNG_TEST_SOCKS_PORT (11181).

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SERVER="$ROOT/bin/socks5d"
CLIENT="$ROOT/bin/client"
PORT=${MNG_TEST_PORT:-18181}
SOCKS_PORT=${MNG_TEST_SOCKS_PORT:-11181}

export SOCKS5_ADMIN_USER=admin
export SOCKS5_ADMIN_PASS=s3cr3t

for bin in "$SERVER" "$CLIENT"; do
    if [ ! -x "$bin" ]; then
        echo "falta $bin: compilar con make" >&2
        exit 2
    fi
done

TMP=$(mktemp -d)
SERVER_PID=
cleanup() {
    [ -n "$SERVER_PID" ] && kill "$SERVER_PID" 2>/dev/null && wait "$SERVER_PID" 2>/dev/null
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM
cd "$TMP" || exit 2

FAILED=0
pass() { echo "OK    $1"; }
fail() { echo "FALLA $1"; FAILED=1; }

# client <entrada>: corre el cliente; deja la salida en $OUT y el código en $CODE
client() {
    OUT=$(printf "$1" | "$CLIENT" -P "$PORT" 2>&1)
    CODE=$?
}

# contains <nombre> <texto esperado>
contains() {
    case "$OUT" in
        *"$2"*) pass "$1" ;;
        *)      fail "$1"; printf '      salida: %s\n' "$OUT" ;;
    esac
}

# code <nombre> <código esperado>
code() {
    if [ "$CODE" -eq "$2" ]; then pass "$1"; else fail "$1 (salió con $CODE, se esperaba $2)"; fi
}

# ---- Arranque ---------------------------------------------------------------

env -u SOCKS5_ADMIN_USER "$SERVER" -p "$SOCKS_PORT" -P "$PORT" >/dev/null 2>err.txt
if [ $? -ne 0 ] && grep -q SOCKS5_ADMIN_USER err.txt; then
    pass "sin credenciales del administrador no arranca"
else
    fail "sin credenciales del administrador no arranca"
fi

"$SERVER" -p "$SOCKS_PORT" -P "$PORT" -u juan:clave 2>server.err &
SERVER_PID=$!
i=0
until printf '' | "$CLIENT" -P "$PORT" >/dev/null 2>&1; do
    i=$((i + 1))
    if [ $i -gt 50 ]; then
        echo "el servidor no arrancó:" >&2
        cat server.err >&2
        exit 2
    fi
    sleep 0.1
done

# ---- Casos ------------------------------------------------------------------

client 'USERS\n'
contains "usuarios de la línea de comandos" "+OK 1 usuarios
juan"
code "salida 0 sin errores" 0

client 'ADDUSER ana x\nPASSWD ana y\n'
contains "alta y cambio de clave" "+OK clave cambiada"
client 'users\n'
contains "los cambios persisten entre sesiones" "juan
ana"

client 'ADDUSER . x\nUSERS\nDELUSER .\n'
contains "dot-stuffing: un usuario '.' no corta la lista" "ana
.
+OK usuario borrado"

client 'METRICS\n'
contains "métricas" "conns_total "
contains "métricas de respuestas" "replies_08 "

# conn.c cuenta cada conexión al proxy. El handshake todavía falla, así que se cierra enseguida.
if command -v nc >/dev/null 2>&1; then
    for i in 1 2 3; do
        printf '\005\001\002' | nc -q 1 127.0.0.1 "$SOCKS_PORT" >/dev/null 2>&1
    done
    sleep 0.3
    client 'METRICS\n'
    contains "las conexiones al proxy se cuentan" "conns_total 3"
    contains "y se descuentan al cerrarse" "conns_current 0"
else
    echo "SALTEA conexiones al proxy (falta nc)"
fi

client 'CONFIG\nHELP\n'
contains "configuración" "buffer_size 16384"
contains "ayuda" "SET <opcion> <valor>"

client 'SET idle_timeout_ms 60000\nCONFIG\n'
contains "SET cambia la configuración en caliente" "idle_timeout_ms 60000"
client 'SET buffer_size 12\n'
contains "SET fuera de rango" "-ERR OUT_OF_RANGE"

client 'ADDUSER juan otra\nUSERS\n'
contains "error informado" "-ERR USER_EXISTS"
code "salida 1 si hubo -ERR" 1

client 'NOEXISTE\n'
contains "comando desconocido" "-ERR UNKNOWN_COMMAND"

client 'QUIT\nUSERS\n'
code "lo que sigue a QUIT no se envía" 0

OUT=$(head -c 8192 /dev/zero | tr '\0' 'A' | "$CLIENT" -P "$PORT" 2>&1)
CODE=$?
contains "comando demasiado largo al final de la entrada" "demasiado largo"
code "salida 1 con un comando demasiado largo" 1

OUT=$(printf 'USERS\n' | SOCKS5_ADMIN_PASS=mal "$CLIENT" -P "$PORT" 2>&1)
CODE=$?
contains "credenciales del administrador inválidas" "AUTH_FAILED"
code "salida 2 sin sesión" 2

# 16 sesiones abiertas: la siguiente recibe BUSY.
HOLDERS=
for i in $(seq 16); do
    (sleep 2) | "$CLIENT" -P "$PORT" >/dev/null 2>&1 &
    HOLDERS="$HOLDERS $!"
done
sleep 0.5
client 'USERS\n'
contains "BUSY con el máximo de sesiones" "BUSY"
code "salida 2 con BUSY" 2
# Solo estos: `wait` sin argumentos esperaría también al servidor.
wait $HOLDERS
sleep 0.2
client 'USERS\n'
code "acepta de nuevo al liberarse" 0

# ---- Resultado ----------------------------------------------------------------

if [ $FAILED -eq 0 ]; then
    echo "PASA"
else
    echo "FALLA"
    exit 1
fi
