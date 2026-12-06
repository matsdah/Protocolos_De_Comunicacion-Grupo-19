#!/bin/sh
#
# escenarios.sh - escenarios 5 (backpressure) y 6 (DNS lento) de docs/pruebas-de-carga.md.
#
#   make clean && make CFLAGS="-O2 -g"     # para medir: -O2 y sin sanitizadores; -g deja
#                                          # constancia de los flags en el binario
#   test/stress/escenarios.sh [5|6|todo] [opciones de escenarios.py]
#
# Corre aislado con `unshare -rn --mount` (sin permisos de administrador): una red propia con solo
# loopback y un resolv.conf que apunta a un DNS controlado que demora `lento.test`. Sin unshare no
# corre: el escenario 6 necesita ese DNS y el 5 se mide mejor sin otro tráfico.
#
# Diferencia con el diseño (pruebas-de-carga.md §3): generador, proxy y origen comparten un
# espacio de red en lugar de tres, y no hay `tc netem`. Para estos dos escenarios alcanza: lo que se
# mide es el aislamiento entre túneles dentro del proxy, no la red.
#
# Opciones útiles: --duracion 30 --ecos 50 --no-leen 50 --consultas 64 --demora 3 --out <carpeta>
# Código de salida: 0 si los escenarios pedidos pasan; 1 si alguno falla; 2 si no se pudo empezar.

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SERVER="$ROOT/bin/socks5d"
CLIENT="$ROOT/bin/client"
WHICH=${1:-todo}
[ $# -gt 0 ] && shift

for bin in "$SERVER" "$CLIENT"; do
    [ -x "$bin" ] || { echo "falta $bin: compilar con make CFLAGS=\"-O2 -g\"" >&2; exit 2; }
done
command -v python3 >/dev/null 2>&1 || { echo "falta python3" >&2; exit 2; }

if [ -z "${ESCENARIOS_NS:-}" ]; then
    if ! unshare -rn --mount true 2>/dev/null; then
        echo "este sistema no permite unshare -rn --mount: los escenarios no se pueden aislar" >&2
        exit 2
    fi
    exec unshare -rn --mount env ESCENARIOS_NS=1 sh "$0" "$WHICH" "$@"
fi

python3 -I - <<'PY' || exit 2
import fcntl, socket, struct
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
flags = struct.unpack("16sH14s", fcntl.ioctl(s, 0x8913, struct.pack("16sH14s", b"lo", 0, b"")))[1]
fcntl.ioctl(s, 0x8914, struct.pack("16sH14s", b"lo", flags | 1, b""))   # IFF_UP
PY
RESOLV=$(mktemp "${TMPDIR:-/tmp}/escenarios_resolv.XXXXXX") || exit 2
# timeout mayor que la demora del DNS lento: si no, getaddrinfo se rinde antes de la respuesta
printf 'nameserver 127.0.0.1\noptions timeout:10 attempts:1\n' > "$RESOLV"
mount --bind "$RESOLV" /etc/resolv.conf || { rm -f "$RESOLV"; exit 2; }
rm -f "$RESOLV"          # el montaje conserva el archivo (mismo criterio que R-44)

exec python3 -I "$ROOT/test/stress/escenarios.py" --server "$SERVER" --client "$CLIENT" \
    --escenario "$WHICH" "$@"
