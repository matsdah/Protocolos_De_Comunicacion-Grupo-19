#!/bin/sh
#
# mng_proto_test.sh - prueba de integración del protocolo de administración, sin bin/client.
#
# Habla directo con el puerto de administración de bin/socks5d con nc, como lo haría otro
# cliente: saludo, autenticación, listas con su punto final y dot-stuffing, errores -ERR,
# pipelining y cierre (docs/protocolo-mng.txt). Las pruebas del cliente están en mng_test.sh.
#
#   test/integration/mng_proto_test.sh
#
# Requiere haber compilado antes con `make`, y nc (netcat-openbsd).
# Puertos: MNG_PROTO_TEST_PORT (por defecto 18381) y MNG_PROTO_TEST_SOCKS_PORT (11381).

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SERVER="$ROOT/bin/socks5d"
PORT=${MNG_PROTO_TEST_PORT:-18381}
SOCKS_PORT=${MNG_PROTO_TEST_SOCKS_PORT:-11381}

export SOCKS5_ADMIN_USER=admin
export SOCKS5_ADMIN_PASS=s3cr3t

if [ ! -x "$SERVER" ]; then
    echo "falta $SERVER: compilar con make" >&2
    exit 2
fi
command -v nc >/dev/null 2>&1 || { echo "falta nc" >&2; exit 2; }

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

# session <entrada>: manda la entrada (printf, con \r\n) y deja la respuesta en $OUT, con los CR
# quitados para comparar. nc -N cierra la escritura al terminar la entrada: el servidor responde
# los comandos completos y cierra (protocolo §7).
session() {
    OUT=$(printf "$1" | nc -N -w 5 127.0.0.1 "$PORT" 2>&1 | tr -d '\r')
}
AUTH='AUTH admin s3cr3t\r\n'

# expect <nombre> <obtenido> <esperado>
expect() {
    if [ "$2" = "$3" ]; then
        pass "$1"
    else
        fail "$1"
        printf '      obtenido:\n%s\n      esperado:\n%s\n' "$2" "$3"
    fi
}

has() {
    case "$2" in
        *"$3"*) pass "$1" ;;
        *)      fail "$1"; printf '      salida:\n%s\n      buscado: %s\n' "$2" "$3" ;;
    esac
}

"$SERVER" -p "$SOCKS_PORT" -P "$PORT" -u juan:clave 2>server.err &
SERVER_PID=$!
for _ in $(seq 50); do
    grep -q "administración en" server.err && break
    sleep 0.1
done

# ---- Saludo y autorización (§3) ----------------------------------------------------------------

session 'QUIT\r\n'
expect "saludo con la versión, y QUIT en AUTORIZACIÓN" "$OUT" "+OK SOCKS5-ADMIN 1
+OK chau"

session 'USERS\r\nQUIT\r\n'
has "un comando antes de AUTH: AUTH_REQUIRED" "$OUT" "-ERR AUTH_REQUIRED"

session 'AUTH admin otra\r\nAUTH admin otra\r\nAUTH admin otra\r\nUSERS\r\n'
FAILS=$(printf '%s\n' "$OUT" | grep -c AUTH_FAILED)
LISTS=$(printf '%s\n' "$OUT" | grep -c usuarios)
expect "tres AUTH fallidos: el servidor cierra" "$FAILS|$LISTS" "3|0"

session "${AUTH}AUTH admin s3cr3t\\r\\nQUIT\\r\\n"
has "AUTH en TRANSACCIÓN: BAD_STATE" "$OUT" "-ERR BAD_STATE"

# ---- Listas (§2.3) -------------------------------------------------------------------------------

session "${AUTH}USERS\\r\\nQUIT\\r\\n"
expect "USERS: +OK, una línea por usuario y el punto final" "$OUT" "+OK SOCKS5-ADMIN 1
+OK autenticado
+OK 1 usuarios
juan
.
+OK chau"

session "${AUTH}ADDUSER . x\\r\\nUSERS\\r\\nDELUSER .\\r\\nQUIT\\r\\n"
has "dot-stuffing: el usuario '.' viaja como '..'" "$OUT" "juan
..
."

session "${AUTH}METRICS\\r\\nQUIT\\r\\n"
BAD=$(printf '%s\n' "$OUT" | sed -n '/^+OK$/,/^\.$/p' | sed '1d;$d' \
      | grep -Evc '^[a-z0-9_]+ [0-9]+$')
expect "METRICS: solo \"nombre valor\" entre el +OK y el punto" "$BAD" 0

session "${AUTH}CONFIG\\r\\nQUIT\\r\\n"
has "CONFIG: nombre valor" "$OUT" "buffer_size 16384"

# ---- Errores (§5) y pipelining (§2.4) ------------------------------------------------------

session "${AUTH}NOEXISTE\\r\\nQUIT\\r\\n"
has "comando desconocido" "$OUT" "-ERR UNKNOWN_COMMAND"
session "${AUTH}ADDUSER juan otra\\r\\nQUIT\\r\\n"
has "ADDUSER repetido" "$OUT" "-ERR USER_EXISTS"
session "${AUTH}SET buffer_size 12\\r\\nQUIT\\r\\n"
has "SET fuera de rango" "$OUT" "-ERR OUT_OF_RANGE"
session "${AUTH}USERS de-mas\\r\\nQUIT\\r\\n"
has "argumentos de más: SYNTAX" "$OUT" "-ERR SYNTAX"
LONGLINE=$(head -c 1100 /dev/zero | tr '\0' A)
session "${AUTH}${LONGLINE}\\r\\nQUIT\\r\\n"
has "línea de más de 1024 bytes: LINE_TOO_LONG" "$OUT" "-ERR LINE_TOO_LONG"

session "${AUTH}ADDUSER ana x\\r\\nPASSWD ana y\\r\\nUSERS\\r\\nDELUSER ana\\r\\nQUIT\\r\\n"
expect "pipelining: las respuestas llegan en orden" "$(printf '%s\n' "$OUT" | sed -n '3,9p')" \
"+OK usuario agregado
+OK clave cambiada
+OK 2 usuarios
juan
ana
.
+OK usuario borrado"

session "${AUTH}QUIT\\r\\nUSERS\\r\\n"
expect "nada después de QUIT" "$(printf '%s\n' "$OUT" | tail -1)" "+OK chau"

session "${AUTH}USERS\\n"
has "sin QUIT: con la escritura cerrada responde lo recibido y cierra (y acepta LF solo)" \
    "$OUT" "+OK 1 usuarios"

if [ $FAILED -eq 0 ]; then
    echo "PASA ESTOICAMENTE! :)"
else
    echo "FALLA POCO ESTOICAMENTE :("
    exit 1
fi
