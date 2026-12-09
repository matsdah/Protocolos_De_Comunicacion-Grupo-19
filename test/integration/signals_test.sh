#!/bin/sh
#
# signals_test.sh - cierre ante señales (decisión 12) con bin/socks5d.
#
#   test/integration/signals_test.sh
#
# Con la primera señal el servidor cierra sus dos sockets pasivos (un cliente nuevo recibe
# ECONNREFUSED en el acto) y espera, sin plazo global, a que terminen las conexiones SOCKS y las
# sesiones de administración ya aceptadas. Una segunda señal termina en el acto.
#
# Requiere nc, curl y python3 (para el origen HTTP y para hablar directo con los puertos).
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
for c in nc curl python3; do
    command -v "$c" >/dev/null 2>&1 || { echo "falta $c" >&2; exit 2; }
done

TMP=$(mktemp -d)
SERVER_PID=
NC_PID=
CURL_PID=
ORIGIN_PID=
cleanup() {
    [ -n "$NC_PID" ] && kill "$NC_PID" 2>/dev/null
    [ -n "$CURL_PID" ] && kill "$CURL_PID" 2>/dev/null
    [ -n "$ORIGIN_PID" ] && kill "$ORIGIN_PID" 2>/dev/null
    [ -n "$SERVER_PID" ] && kill -s KILL "$SERVER_PID" 2>/dev/null
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM
cd "$TMP" || exit 2

FAILED=0
pass() { echo "OK    $1"; }
fail() { echo "FALLA $1"; FAILED=1; }
# expect <nombre> <valor> <esperado>: pasa si son iguales; si no, muestra el valor obtenido
expect() {
    if [ "$2" = "$3" ]; then pass "$1"; else fail "$1 ($2)"; fi
}

now_ms() { echo $(( $(date +%s%N) / 1000000 )); }

# Espera a que anuncie sus puertos: recién ahí tiene instalados los manejadores de
# señales (una señal anterior lo mataría, o se ignoraría si es SIGINT en segundo plano).
start_server() {
    : >"$TMP/server.err"
    "$SERVER" -p "$SOCKS_PORT" -P "$MNG_PORT" "$@" 2>"$TMP/server.err" &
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
    ( sleep 30; kill -s KILL "$SERVER_PID" 2>/dev/null ) &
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

# Ayudante en Python: habla directo con los puertos, sin bin/client, para distinguir un rechazo
# del socket pasivo (ECONNREFUSED al conectar) de un plazo vencido o de un cierre posterior.
cat >"$TMP/sig_helper.py" <<'EOF'
import hashlib, http.server, os, signal, socket, sys, time

def lines(f):
    for raw in f:
        yield raw.decode("ascii", "replace").rstrip("\r\n")

def admin_session(port):
    s = socket.create_connection(("127.0.0.1", port), timeout=5)
    f = s.makefile("rb")
    it = lines(f)
    greeting = next(it)
    if not greeting.startswith("+OK"):
        raise SystemExit("saludo: %r" % greeting)
    s.sendall(("AUTH %s %s\r\n" % (os.environ["SOCKS5_ADMIN_USER"],
                                    os.environ["SOCKS5_ADMIN_PASS"])).encode())
    r = next(it)
    if not r.startswith("+OK"):
        raise SystemExit("AUTH: %r" % r)
    return s, it

def metrics(s, it):
    s.sendall(b"METRICS\r\n")
    head = next(it)
    if not head.startswith("+OK"):
        raise SystemExit("METRICS: %r" % head)
    m = {}
    for l in it:
        if l == ".":
            return m
        k, _, v = l.partition(" ")
        m[k] = v
    raise SystemExit("METRICS sin el punto final")

cmd = sys.argv[1]
if cmd == "metric":                  # metric PUERTO NOMBRE: imprime el valor
    s, it = admin_session(int(sys.argv[2]))
    print(metrics(s, it).get(sys.argv[3], "?"))
    s.sendall(b"QUIT\r\n"); next(it); s.close()
elif cmd == "refused":               # refused PUERTO: 0 solo si connect() da ECONNREFUSED en 1 s
    s = socket.socket()
    s.settimeout(1)
    try:
        s.connect(("127.0.0.1", int(sys.argv[2])))
        print("conectó")
        sys.exit(1)
    except ConnectionRefusedError:
        print("ECONNREFUSED")
    except OSError as e:
        print("otro error: %r" % e)
        sys.exit(1)
elif cmd == "admin":                 # admin PUERTO PID: sesión autenticada que sobrevive a SIGTERM
    s, it = admin_session(int(sys.argv[2]))
    pid = int(sys.argv[3])
    os.kill(pid, signal.SIGTERM)
    time.sleep(0.5)
    try:
        m = metrics(s, it)
    except (OSError, StopIteration) as e:
        raise SystemExit("METRICS después de SIGTERM: %r" % e)
    if "conns_total" not in m:
        raise SystemExit("METRICS incompleto: %r" % m)
    s.sendall(b"QUIT\r\n")
    bye = next(it)
    if not bye.startswith("+OK"):
        raise SystemExit("QUIT: %r" % bye)
    s.close()
    print("METRICS completo (%d métricas) y QUIT +OK después de SIGTERM" % len(m))
elif cmd == "origin":                # origin DIR: sirve DIR por HTTP e imprime el puerto
    os.chdir(sys.argv[2])
    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *a): pass
    class QuietServer(http.server.ThreadingHTTPServer):
        def handle_error(self, *a): pass    # un cliente cortado no es un error del origen
    srv = QuietServer(("127.0.0.1", 0), Quiet)
    print(srv.server_address[1], flush=True)
    srv.serve_forever()
EOF
helper() { python3 -I "$TMP/sig_helper.py" "$@"; }

# Origen HTTP con un archivo de 20 MiB: con curl --limit-rate 2M la descarga tarda ~10 s.
mkdir -p "$TMP/www"
head -c 20971520 /dev/urandom >"$TMP/www/grande.bin"
BIG_SHA=$(sha256sum "$TMP/www/grande.bin" | cut -d' ' -f1)
BIG_SIZE=20971520
python3 -I "$TMP/sig_helper.py" origin "$TMP/www" >"$TMP/origin.port" &
ORIGIN_PID=$!
for _ in $(seq 50); do [ -s "$TMP/origin.port" ] && break; sleep 0.1; done
WEB_PORT=$(cat "$TMP/origin.port")
[ -n "$WEB_PORT" ] || { echo "no arrancó el origen" >&2; exit 2; }

# start_download: descarga grande.bin por el proxy, de a 2 MiB/s; retorna al llegar los primeros
# bytes
start_download() {
    rm -f "$TMP/bajado.bin"
    curl -sS --noproxy '' --max-time 60 --limit-rate 2M \
        --socks5 "juan:clave@127.0.0.1:$SOCKS_PORT" \
        -o "$TMP/bajado.bin" "http://127.0.0.1:$WEB_PORT/grande.bin" 2>"$TMP/curl.err" &
    CURL_PID=$!
    for _ in $(seq 50); do
        [ -s "$TMP/bajado.bin" ] && return 0
        sleep 0.1
    done
    return 1
}

size_of() { wc -c <"$1" 2>/dev/null | tr -d ' ' || echo 0; }

# ---- Sin conexiones: termina enseguida ----------------------------------------
start_server
signal_server TERM
wait_server
check "SIGTERM sin conexiones" 0 1000

start_server
signal_server INT
wait_server
check "SIGINT sin conexiones" 0 1000

# ---- Rechazo inmediato en los dos puertos -------------------------------------
# Una conexión SOCKS ya aceptada (confirmado con conns_current) mantiene vivo al servidor; después
# de la señal, conectar a cualquiera de los dos puertos tiene que dar ECONNREFUSED. La conexión de
# control no envía nada: la cierra el plazo del handshake (10 s), no un plazo global.
start_server
idle_conn
CURRENT=$(helper metric "$MNG_PORT" conns_current 2>&1)
expect "conexión de control aceptada" "conns_current $CURRENT" "conns_current 1"
signal_server TERM
sleep 0.3
expect "rechazo inmediato en el puerto SOCKS" "$(helper refused "$SOCKS_PORT" 2>&1)" ECONNREFUSED
expect "rechazo inmediato en el puerto de administración" "$(helper refused "$MNG_PORT" 2>&1)" \
    ECONNREFUSED
sleep 5
ALIVE=no
kill -0 "$SERVER_PID" 2>/dev/null && ALIVE=sí
expect "sigue vivo a los 5 s de la señal" "$ALIVE" sí
wait_server
check "termina cuando vence el plazo del handshake de la conexión" 9000 12500
close_idle

# ---- Una descarga larga termina entera -----------------------------------------
# La señal llega con la descarga ya en curso; tiene que terminar más de 5 s después, con curl en 0
# y el archivo idéntico al del origen.
start_server -u juan:clave
if start_download; then pass "descarga en curso"; else fail "descarga en curso"; fi
signal_server TERM
wait "$CURL_PID"
CURL_RC=$?
CURL_PID=
DOWNLOAD_MS=$(( $(now_ms) - START ))
GOT_SIZE=$(size_of "$TMP/bajado.bin")
GOT_SHA=$(sha256sum "$TMP/bajado.bin" | cut -d' ' -f1)
if [ "$CURL_RC" -eq 0 ] && [ "$GOT_SIZE" -eq "$BIG_SIZE" ] && [ "$GOT_SHA" = "$BIG_SHA" ] \
   && [ "$DOWNLOAD_MS" -gt 5000 ]; then
    pass "descarga íntegra después de la señal (${DOWNLOAD_MS} ms desde la señal, SHA-256 igual)"
else
    fail "descarga íntegra después de la señal (curl $CURL_RC, $GOT_SIZE de $BIG_SIZE bytes, \
${DOWNLOAD_MS} ms; $(cat "$TMP/curl.err"))"
fi
wait_server
check "termina al completarse la descarga" "$DOWNLOAD_MS" $((DOWNLOAD_MS + 1500))

# ---- Una sesión de administración abierta también se espera ---------------------
# Sin conexiones SOCKS: la única abierta es una sesión autenticada. El ayudante manda SIGTERM
# desde la sesión, comprueba que METRICS responde completo y cierra con QUIT.
start_server
R=$(helper admin "$MNG_PORT" "$SERVER_PID" 2>&1)
START=$(now_ms)
case "$R" in
    "METRICS completo"*) pass "sesión de administración atendida después de la señal" ;;
    *) fail "sesión de administración atendida después de la señal ($R)" ;;
esac
wait_server
check "termina al cerrarse la sesión de administración" 0 1500

# ---- Una segunda señal termina en el acto -------------------------------------
start_server
idle_conn
signal_server TERM
sleep 0.5
kill -s INT "$SERVER_PID"
wait_server
check "segunda señal" 400 1500
close_idle

# Con una descarga en curso: después de la primera señal sigue avanzando; la segunda la corta.
start_server -u juan:clave
start_download
signal_server TERM
sleep 0.5
S1=$(size_of "$TMP/bajado.bin")
S2=$S1
for _ in $(seq 30); do       # curl --limit-rate escribe a rachas: hasta 3 s para ver que crece
    sleep 0.1
    S2=$(size_of "$TMP/bajado.bin")
    [ "$S2" -gt "$S1" ] && break
done
if [ "$S2" -gt "$S1" ]; then
    pass "la descarga sigue después de la primera señal ($S1 → $S2 bytes)"
else
    fail "la descarga sigue después de la primera señal ($S1 → $S2 bytes)"
fi
signal_server INT
wait_server
check "segunda señal con una descarga en curso" 0 1500
wait "$CURL_PID"
CURL_RC=$?
CURL_PID=
GOT_SIZE=$(size_of "$TMP/bajado.bin")
if [ "$CURL_RC" -ne 0 ] && [ "$GOT_SIZE" -lt "$BIG_SIZE" ]; then
    pass "la segunda señal corta la descarga (curl $CURL_RC, $GOT_SIZE bytes)"
else
    fail "la segunda señal corta la descarga (curl $CURL_RC, $GOT_SIZE bytes)"
fi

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
    echo "PASA ESTOICAMENTE! :)"
else
    echo "--- stderr del servidor:"
    cat "$TMP/server.err"
fi
exit "$FAILED"
