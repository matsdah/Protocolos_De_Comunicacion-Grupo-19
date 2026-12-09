#!/bin/sh
#
# mng_addr_test.sh - la administración no arranca en una dirección comodín (R-11, opción D).
#
#   test/integration/mng_addr_test.sh
#
# Cada forma del comodín que acepta getaddrinfo tiene que terminar con código 1 y el
# mensaje; una IP concreta tiene que arrancar.
#
# Puertos: MNG_ADDR_TEST_SOCKS_PORT (por defecto 11291) y MNG_ADDR_TEST_MNG_PORT (18291).

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SERVER="$ROOT/bin/socks5d"
SOCKS_PORT=${MNG_ADDR_TEST_SOCKS_PORT:-11291}
MNG_PORT=${MNG_ADDR_TEST_MNG_PORT:-18291}

export SOCKS5_ADMIN_USER=admin
export SOCKS5_ADMIN_PASS=s3cr3t

if [ ! -x "$SERVER" ]; then
    echo "falta $SERVER: compilar con make" >&2
    exit 2
fi

TMP=$(mktemp -d)
SERVER_PID=
cleanup() {
    [ -n "$SERVER_PID" ] && kill -s KILL "$SERVER_PID" 2>/dev/null
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM
cd "$TMP" || exit 2

FAILED=0
pass() { echo "OK    $1"; }
fail() { echo "FALLA $1"; FAILED=1; }

# rejects <-L>: tiene que terminar enseguida con código 1 y el mensaje de R-11
rejects() {
    timeout 5 "$SERVER" -p "$SOCKS_PORT" -P "$MNG_PORT" -L "$1" 2>"$TMP/server.err"
    code=$?
    if [ "$code" -eq 1 ] && grep -q "requiere una IP concreta" "$TMP/server.err"; then
        pass "-L $1 no arranca (código 1)"
    else
        fail "-L $1: código $code, stderr: $(cat "$TMP/server.err")"
    fi
}

for addr in 0.0.0.0 0 0.0 000.000.000.000 :: 0::0 ::ffff:0.0.0.0; do
    rejects "$addr"
done

# Una IP concreta arranca: espera el anuncio de los puertos y lo termina con SIGTERM.
"$SERVER" -p "$SOCKS_PORT" -P "$MNG_PORT" -L 127.0.0.1 2>"$TMP/server.err" &
SERVER_PID=$!
started=0
for _ in $(seq 50); do
    if grep -q "administración en 127.0.0.1:$MNG_PORT" "$TMP/server.err"; then
        started=1
        break
    fi
    kill -0 "$SERVER_PID" 2>/dev/null || break
    sleep 0.1
done
if [ "$started" -eq 1 ]; then
    pass "-L 127.0.0.1 arranca"
else
    fail "-L 127.0.0.1 no arrancó: $(cat "$TMP/server.err")"
fi
kill -s TERM "$SERVER_PID" 2>/dev/null
wait "$SERVER_PID" 2>/dev/null
SERVER_PID=

if [ "$FAILED" -eq 0 ]; then
    echo "PASA ESTOICAMENTE! :)"
fi
exit "$FAILED"
