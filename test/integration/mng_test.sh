#!/bin/sh
#
# mng_test.sh - prueba de integración del cliente de administración (bin/client).
#
# Levanta bin/socks5d en un directorio temporal (ahí quedan sus registros) y prueba cada
# subcomando, la salida y los códigos de salida (decisión 8). Los casos de transporte (servidor
# mudo, respuesta incompleta, corte antes de confirmar) usan servidores falsos en Python, y los
# envíos y lecturas parciales, una biblioteca precargada que los fuerza. El protocolo en sí se
# prueba aparte, directo al puerto: mng_proto_test.sh.
#
#   test/integration/mng_test.sh
#
# Requiere haber compilado antes con `make`, y nc, python3 y cc (para la biblioteca precargada).
# Tarda ~40 s: tres casos esperan el plazo de 10 s del cliente.
# Puertos: MNG_TEST_PORT (por defecto 18181), MNG_TEST_PORT + 1 (servidores falsos) y
# MNG_TEST_SOCKS_PORT (11181).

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
for c in nc python3 cc; do
    command -v "$c" >/dev/null 2>&1 || { echo "falta $c" >&2; exit 2; }
done

TMP=$(mktemp -d)
SERVER_PID=
FAKE_PID=
HOLDERS=
cleanup() {
    [ -n "$HOLDERS" ] && kill $HOLDERS 2>/dev/null
    [ -n "$FAKE_PID" ] && kill "$FAKE_PID" 2>/dev/null
    [ -n "$SERVER_PID" ] && kill "$SERVER_PID" 2>/dev/null && wait "$SERVER_PID" 2>/dev/null
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM
cd "$TMP" || exit 2

FAILED=0
pass() { echo "OK    $1"; }
fail() { echo "FALLA $1"; FAILED=1; }
now_ms() { echo $(( $(date +%s%N) / 1000000 )); }

# client <args>...: corre el cliente; deja stdout en $OUT, stderr en $ERR y el código en $CODE
client() {
    "$CLIENT" "$@" >"$TMP/out" 2>"$TMP/err"
    CODE=$?
    OUT=$(cat "$TMP/out")
    ERR=$(cat "$TMP/err")
}

# expect <nombre> <obtenido> <esperado>
expect() {
    if [ "$2" = "$3" ]; then
        pass "$1"
    else
        fail "$1"
        printf '      obtenido: %s\n      esperado: %s\n' "$2" "$3"
    fi
}

# has <nombre> <texto> <buscado>
has() {
    case "$2" in
        *"$3"*) pass "$1" ;;
        *)      fail "$1"; printf '      salida: %s\n      buscado: %s\n' "$2" "$3" ;;
    esac
}

# within <nombre> <ms> <mínimo> <máximo>
within() {
    if [ "$2" -ge "$3" ] && [ "$2" -le "$4" ]; then pass "$1 ($2 ms)"; else fail "$1 ($2 ms)"; fi
}

# ---- Servidores falsos ----------------------------------------------------------------------
# fake.py MODO PUERTO REGISTRO: acepta una conexión y se porta según MODO. REGISTRO guarda lo que
# recibió (vacío si nadie se conectó). Imprime "listo" cuando escucha.
cat >"$TMP/fake.py" <<'EOF'
import socket, sys, time
modo, port, log = sys.argv[1], int(sys.argv[2]), sys.argv[3]
open(log, "wb").close()
srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", port)); srv.listen(1)
print("listo", flush=True)
c, _ = srv.accept()
f = c.makefile("rb")
def line():
    l = f.readline()
    with open(log, "ab") as g:
        g.write(l)
    return l
def send(b):
    c.sendall(b)
OK = b"+OK SOCKS5-ADMIN 1\r\n"
AUTH_OK = b"+OK autenticado\r\n"
if modo == "registro":                  # solo registra lo que llega
    line()
elif modo == "mudo":                    # acepta y nunca saluda
    time.sleep(30)
elif modo == "auth-tarde":              # confirma AUTH a los 6 s y después no responde
    send(OK); line(); time.sleep(6); send(AUTH_OK); line(); time.sleep(30)
elif modo == "lista-incompleta":        # la lista se corta antes del punto final
    send(OK); line(); send(AUTH_OK); line()
    send(b"+OK 2 usuarios\r\njuan\r\n"); c.close()
elif modo == "corta-antes":             # recibe el comando y cierra sin responder
    send(OK); line(); send(AUTH_OK); line(); c.close()
elif modo == "quit-perdido":            # responde el comando y cierra sin responder el QUIT
    send(OK); line(); send(AUTH_OK); line()
    send(b"+OK usuario agregado\r\n"); line(); c.close()
elif modo == "timeout-aviso":           # en lugar de la respuesta, el aviso de plazo vencido
    send(OK); line(); send(AUTH_OK); line()
    send(b"-ERR TIMEOUT se vencio el plazo\r\n"); c.close()
elif modo == "busy":                    # sin lugar: BUSY en lugar del saludo
    send(b"-ERR BUSY demasiadas sesiones\r\n"); c.close()
elif modo == "auth-err":                # AUTH rechazado
    send(OK); line(); send(b"-ERR AUTH_FAILED credenciales invalidas\r\n"); time.sleep(1)
elif modo == "goteo":                   # todo de a un byte: lecturas parciales
    def drip(b):
        for x in b:
            c.sendall(bytes([x])); time.sleep(0.002)
    drip(OK); line(); drip(AUTH_OK); line()
    drip(b"+OK\r\nconns_total 7\r\nconns_current 1\r\nnueva_metrica 9\r\n"
         b"otra_metrica n/a\r\n.\r\n"); line()
    drip(b"+OK chau\r\n")
elif modo == "auth-okay":               # "+OKAY" no es "+OK": no autentica
    send(OK); line(); send(b"+OKAY\r\n"); line(); time.sleep(1)
elif modo == "cmd-okay":                # "+OKAY" como respuesta al comando
    send(OK); line(); send(AUTH_OK); line(); send(b"+OKAY\r\n"); line()
elif modo == "err-sin-codigo":          # "-ERR" sin código
    send(OK); line(); send(AUTH_OK); line(); send(b"-ERR\r\n"); line()
elif modo == "lf-solo":                 # respuesta con LF solo
    send(OK); line(); send(AUTH_OK); line(); send(b"+OK usuario agregado\n"); line()
elif modo == "nul":                     # un NUL dentro de la línea
    send(OK); line(); send(AUTH_OK); line(); send(b"+OK usuario\x00 agregado\r\n"); line()
elif modo == "metrica-invalida":        # una métrica conocida con un valor que no es decimal
    send(OK); line(); send(AUTH_OK); line()
    send(b"+OK\r\nconns_total n/a\r\nconns_current 0\r\n.\r\n"); line()
elif modo == "quit-mudo":               # responde el comando y no responde el QUIT
    send(OK); line(); send(AUTH_OK); line(); send(b"+OK usuario agregado\r\n"); line()
    time.sleep(30)
elif modo == "todo-junto":              # a los 500 ms, todas las respuestas juntas
    time.sleep(0.5)
    send(OK + AUTH_OK + b"+OK usuario agregado\r\n+OK chau\r\n")
    line(); line(); line()
time.sleep(0.5)
EOF
# fake <modo> <puerto>: levanta un servidor falso y espera a que escuche
fake() {
    : >"$TMP/fake.out"
    python3 -I "$TMP/fake.py" "$1" "$2" "$TMP/recibido-$1" >"$TMP/fake.out" 2>&1 &
    FAKE_PID=$!
    for _ in $(seq 50); do grep -q listo "$TMP/fake.out" 2>/dev/null && return; sleep 0.1; done
    echo "no arrancó el servidor falso $1" >&2
    exit 2
}
fake_done() { kill "$FAKE_PID" 2>/dev/null; wait "$FAKE_PID" 2>/dev/null; FAKE_PID=; }
FPORT=$((PORT + 1))

# Biblioteca precargada: send() devuelve EAGAIN una vez de cada dos y, cuando envía, manda un
# solo byte; recv() lee de a un byte. Fuerza las escrituras parciales y el camino de POLLOUT.
cat >"$TMP/parciales.c" <<'EOF'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <sys/socket.h>
static int turno;
ssize_t send(int fd, const void *b, size_t n, int fl){
    static ssize_t (*real)(int, const void *, size_t, int);
    if(!real) real = (ssize_t (*)(int, const void *, size_t, int))dlsym(RTLD_NEXT, "send");
    if(turno++ % 2 == 0){ errno = EAGAIN; return -1; }
    return real(fd, b, n > 1 ? 1 : n, fl);
}
ssize_t recv(int fd, void *b, size_t n, int fl){
    static ssize_t (*real)(int, void *, size_t, int);
    if(!real) real = (ssize_t (*)(int, void *, size_t, int))dlsym(RTLD_NEXT, "recv");
    return real(fd, b, n > 1 ? 1 : n, fl);
}
EOF
cc -shared -fPIC -o "$TMP/parciales.so" "$TMP/parciales.c" -ldl \
    || { echo "no compila la biblioteca precargada" >&2; exit 2; }

# Biblioteca precargada: CLOCK_MONOTONIC salta 60 s pasados 300 ms reales desde la primera
# lectura (la que fija el plazo). Con el servidor falso "todo-junto", que manda todas las
# respuestas juntas a los 500 ms, el plazo ya venció cuando llegan, y la E/S siguiente avanza sin
# esperar en poll: las respuestas están en el buffer y los envíos salen en el acto.
cat >"$TMP/reloj.c" <<'EOF'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <time.h>
static struct timespec inicio;
int clock_gettime(clockid_t id, struct timespec *ts){
    static int (*real)(clockid_t, struct timespec *);
    if(!real) real = (int (*)(clockid_t, struct timespec *))dlsym(RTLD_NEXT, "clock_gettime");
    const int r = real(id, ts);
    if(id == CLOCK_MONOTONIC){
        if(inicio.tv_sec == 0 && inicio.tv_nsec == 0){
            inicio = *ts;
        }else if((ts->tv_sec - inicio.tv_sec) * 1000 + (ts->tv_nsec - inicio.tv_nsec) / 1000000
                 > 300){
            ts->tv_sec += 60;
        }
    }
    return r;
}
EOF
cc -shared -fPIC -o "$TMP/reloj.so" "$TMP/reloj.c" -ldl \
    || { echo "no compila la biblioteca precargada del reloj" >&2; exit 2; }

# ---- Arranque ---------------------------------------------------------------------------------

env -u SOCKS5_ADMIN_USER "$SERVER" -p "$SOCKS_PORT" -P "$PORT" >/dev/null 2>err.txt
if [ $? -ne 0 ] && grep -q SOCKS5_ADMIN_USER err.txt; then
    pass "sin credenciales del administrador el servidor no arranca"
else
    fail "sin credenciales del administrador el servidor no arranca"
fi

"$SERVER" -p "$SOCKS_PORT" -P "$PORT" -u juan:clave 2>server.err &
SERVER_PID=$!
i=0
until "$CLIENT" -P "$PORT" users >/dev/null 2>&1; do
    i=$((i + 1))
    if [ $i -gt 50 ]; then
        echo "el servidor no arrancó:" >&2
        cat server.err >&2
        exit 2
    fi
    sleep 0.1
done

# ---- Subcomandos: salida y código 0 -----------------------------------------------------------

client -h
expect "-h: código 0" "$CODE" 0
has "-h: lista los subcomandos" "$OUT" "add-user <usuario> <clave>"
client -v
expect "-v: código 0" "$CODE" 0

client -P "$PORT" users
expect "users: un usuario por línea" "$CODE $OUT" "0 juan"

client -P "$PORT" add-user pablito pass1234
expect "add-user (el ejemplo de la cátedra)" "$CODE $OUT" "0 Usuario pablito agregado."
client -P "$PORT" users
expect "users: el alta persiste" "$CODE $(echo $OUT)" "0 juan pablito"

client -P "$PORT" passwd pablito nueva
expect "passwd" "$CODE $OUT" "0 Clave de pablito cambiada."

client -P "$PORT" add-user . x
expect "add-user de un usuario '.'" "$CODE" 0
client -P "$PORT" users
expect "users: sin dot-stuffing y con la lista completa" "$(echo $OUT)" "juan pablito ."
client -P "$PORT" del-user .
expect "del-user" "$CODE $OUT" "0 Usuario . borrado."

client -P "$PORT" metrics
expect "metrics: código 0" "$CODE" 0
BAD=$(printf '%s\n' "$OUT" | grep -Evc '^[a-z0-9_]+ [0-9]+$')
expect "metrics: solo líneas \"clave valor\"" "$BAD" 0
has "metrics: replies_08" "$OUT" "replies_08 "
has "metrics: uptime_ms" "$OUT" "uptime_ms "

# conn.c cuenta cada conexión al proxy. El handshake falla, así que se cierra enseguida.
for i in 1 2 3; do
    printf '\005\001\002' | nc -q 1 127.0.0.1 "$SOCKS_PORT" >/dev/null 2>&1
done
sleep 0.3
client -P "$PORT" metrics
has "las conexiones al proxy se cuentan" "$OUT" "conns_total 3"
has "y se descuentan al cerrarse" "$OUT" "conns_current 0"

client -P "$PORT" config
expect "config: código 0" "$CODE" 0
has "config: clave valor" "$OUT" "buffer_size 16384"
client -P "$PORT" set idle_timeout_ms 60000
expect "set" "$CODE $OUT" "0 idle_timeout_ms = 60000."
client -P "$PORT" config
has "set cambia la configuración en caliente" "$OUT" "idle_timeout_ms 60000"

# ---- Código 1: el servidor rechazó el subcomando ----------------------------------------------

client -P "$PORT" add-user juan otra
expect "add-user repetido: código 1 y nada en stdout" "$CODE|$OUT" "1|"
expect "add-user repetido: error con el código del protocolo" "$ERR" \
    "Error: el usuario ya existe (USER_EXISTS)"
client -P "$PORT" del-user nadie
expect "del-user inexistente" "$CODE $ERR" "1 Error: el usuario no existe (USER_NOT_FOUND)"
client -P "$PORT" set buffer_size 12
expect "set fuera de rango" "$CODE $ERR" "1 Error: valor fuera de rango (OUT_OF_RANGE)"
client -P "$PORT" set color azul
expect "set de una opción que no existe" "$CODE $ERR" \
    "1 Error: la opción no existe (UNKNOWN_OPTION)"
client -P "$PORT" add-user a:b x
expect "add-user con ':' (lo valida el servidor)" "$CODE" 1
has "add-user con ':': USER_INVALID" "$ERR" "(USER_INVALID)"

# ---- Código 2: uso incorrecto; no se conecta ----------------------------------------------------
# Contra un servidor falso que registra lo que recibe: tiene que quedar sin conexiones.
fake registro "$FPORT"
client -P "$FPORT"
expect "sin subcomando" "$CODE" 2
client -P "$FPORT" listar
expect "subcomando desconocido" "$CODE" 2
client -P "$FPORT" users extra
expect "operandos de más" "$CODE" 2
client -P "$FPORT" add-user solo
expect "operandos de menos" "$CODE" 2
client -L localhost -P "$FPORT" users
expect "-L con un nombre" "$CODE" 2
has "-L con un nombre: lo explica" "$ERR" "numérica"
client -P "$FPORT" add-user "con espacio" x
expect "operando con un espacio" "$CODE" 2
client -P "$FPORT" add-user "" x
expect "operando vacío" "$CODE" 2
client -P "$FPORT" add-user "$(printf 'a\r\nDELUSER juan')" x
expect "operando con CR y LF (inyección de un DELUSER)" "$CODE" 2
client -P "$FPORT" add-user "$(head -c 1100 /dev/zero | tr '\0' a)" x
expect "operandos que no entran en una línea" "$CODE" 2
SOCKS5_ADMIN_PASS="con espacio" client -P "$FPORT" users
expect "credenciales locales inválidas: código 3" "$CODE" 3
env -u SOCKS5_ADMIN_PASS "$CLIENT" -P "$FPORT" users >/dev/null 2>&1
expect "credenciales ausentes: código 3" "$?" 3
expect "ninguno de esos casos se conectó" "$(wc -c <"$TMP/recibido-registro" | tr -d ' ')" 0
fake_done
client -P "$PORT" users
expect "la inyección no borró a juan" "$(echo $OUT)" "juan pablito"

# ---- Código 3: sin sesión o sin resultado confirmado ---------------------------------------------

SOCKS5_ADMIN_PASS=mal client -P "$PORT" users
expect "credenciales rechazadas por el servidor" "$CODE" 3
has "credenciales rechazadas: AUTH_FAILED" "$ERR" "(AUTH_FAILED)"
client -P "$FPORT" users
expect "servidor apagado" "$CODE" 3

# 16 sesiones abiertas (sin autenticar, retienen su lugar): la siguiente recibe BUSY.
for i in $(seq 16); do
    sleep 3 | nc 127.0.0.1 "$PORT" >/dev/null 2>&1 &
    HOLDERS="$HOLDERS $!"
done
sleep 0.5
client -P "$PORT" users
expect "BUSY en el saludo: código 3" "$CODE" 3
has "BUSY en el saludo: lo informa" "$ERR" "(BUSY)"
kill $HOLDERS 2>/dev/null
wait $HOLDERS 2>/dev/null
HOLDERS=
sleep 0.3
client -P "$PORT" users
expect "acepta de nuevo al liberarse" "$CODE" 0

fake busy "$FPORT"
client -P "$FPORT" users
fake_done
expect "BUSY del servidor falso" "$CODE" 3
fake auth-err "$FPORT"
client -P "$FPORT" users
fake_done
expect "-ERR en AUTH: código 3, no 1" "$CODE" 3

fake mudo "$FPORT"
T0=$(now_ms)
client -P "$FPORT" users
T=$(( $(now_ms) - T0 ))
fake_done
expect "servidor que nunca saluda: código 3" "$CODE" 3
within "y sale a los ~10 s" "$T" 9500 11500

fake auth-tarde "$FPORT"
T0=$(now_ms)
client -P "$FPORT" users
T=$(( $(now_ms) - T0 ))
fake_done
expect "AUTH confirmado a los 6 s y después mudo: código 3" "$CODE" 3
within "un solo plazo para toda la sesión: sale a los ~10 s desde el inicio" "$T" 9500 11500

fake lista-incompleta "$FPORT"
client -P "$FPORT" users
fake_done
expect "lista sin el punto final: código 3 y nada en stdout" "$CODE|$OUT" "3|"

fake corta-antes "$FPORT"
client -P "$FPORT" add-user nuevo clave
fake_done
expect "corte antes de confirmar un add-user: código 3" "$CODE" 3
has "y avisa que quedó sin confirmar" "$ERR" "sin confirmar"

fake timeout-aviso "$FPORT"
client -P "$FPORT" add-user nuevo clave
fake_done
expect "-ERR TIMEOUT en lugar de la respuesta: código 3, no 1" "$CODE" 3
has "-ERR TIMEOUT: sin confirmar" "$ERR" "sin confirmar"

fake quit-perdido "$FPORT"
client -P "$FPORT" add-user nuevo clave
fake_done
expect "respuesta completa y QUIT perdido: conserva el 0" "$CODE $OUT" "0 Usuario nuevo agregado."

fake goteo "$FPORT"
client -P "$FPORT" metrics
fake_done
expect "respuestas de a un byte: código 0" "$CODE" 0
expect "metrics ignora las métricas que no conoce (aunque su valor no sea decimal)" "$(echo $OUT)" \
    "conns_total 7 conns_current 1"
has "el comando llegó entero al servidor" "$(cat "$TMP/recibido-goteo")" "METRICS"

# ---- Respuestas mal formadas: no confirman nada (código 3, stdout vacío) ----------------------

fake auth-okay "$FPORT"
client -P "$FPORT" add-user nuevo clave
fake_done
expect "\"+OKAY\" en AUTH: código 3 y nada en stdout" "$CODE|$OUT" "3|"
expect "y el comando no se envió" "$(grep -c ADDUSER "$TMP/recibido-auth-okay")" 0
for m in cmd-okay err-sin-codigo lf-solo nul; do
    fake "$m" "$FPORT"
    client -P "$FPORT" add-user nuevo clave
    fake_done
    expect "respuesta mal formada ($m): código 3 y nada en stdout" "$CODE|$OUT" "3|"
    has "respuesta mal formada ($m): sin confirmar" "$ERR" "sin confirmar"
done
fake metrica-invalida "$FPORT"
client -P "$FPORT" metrics
fake_done
expect "métrica conocida con un valor no decimal: código 3 y nada en stdout" "$CODE|$OUT" "3|"

# ---- El plazo también vale cuando la E/S avanza sin esperar --------------------------------------

fake todo-junto "$FPORT"
LD_PRELOAD="$TMP/reloj.so" client -P "$FPORT" add-user nuevo clave
fake_done
expect "con el plazo vencido no acepta respuestas que ya estaban en el buffer" "$CODE|$OUT" "3|"

fake quit-mudo "$FPORT"
T0=$(now_ms)
client -P "$FPORT" add-user nuevo clave
T=$(( $(now_ms) - T0 ))
fake_done
expect "respuesta completa y el plazo vence en el QUIT: conserva el 0" "$CODE $OUT" \
    "0 Usuario nuevo agregado."
within "y sale al vencer el plazo" "$T" 9500 11500

# Envíos parciales y EAGAIN en cada send(), y recv() de a un byte, contra el servidor real.
LONG=$(head -c 250 /dev/zero | tr '\0' p)   # 255 como máximo (USER_INVALID)
LD_PRELOAD="$TMP/parciales.so" client -P "$PORT" add-user parcial "$LONG"
expect "envíos parciales con EAGAIN: código 0" "$CODE $OUT" "0 Usuario parcial agregado."
LD_PRELOAD="$TMP/parciales.so" client -P "$PORT" users
expect "lecturas de a un byte: la lista completa" "$CODE $(echo $OUT)" "0 juan pablito parcial"

# ---- Resultado ----------------------------------------------------------------------------------

if [ $FAILED -eq 0 ]; then
    echo "PASA ESTOICAMENTE! :)"
else
    echo "FALLA POCO ESTOICAMENTE :("
    exit 1
fi
