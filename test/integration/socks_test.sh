#!/bin/sh
#
# socks_test.sh - SOCKSv5 de punta a punta contra bin/socks5d: casos de protocolo y N clientes
# simultáneos. Las verificaciones están en socks_check.py (Python 3, biblioteca estándar).
#
#   test/integration/socks_test.sh [todo|funcional|carga]
#
# Requiere haber compilado con `make` (o `make SAN=1` para correr con ASan/UBSan). Dependencias
# fuera de make: python3; curl para el caso de interoperabilidad (sin curl, ese caso se omite).
#
# Si el sistema permite `unshare -rn --mount` (espacios de nombres de usuario, sin permisos de
# administrador), todo corre aislado: una red propia con solo loopback y un resolv.conf que
# apunta a un DNS controlado (eco.test, web.test, seis.test, y NXDOMAIN para el resto). Si no,
# corre en el sistema y los casos que necesitan el DNS controlado se informan como OMITIDA.
#
# Variables:
#   SOCKS_TEST_CLIENTS   clientes simultáneos (por defecto 500)
#   SOCKS_TEST_WRAPPER   prefijo para socks5d, por ejemplo
#                        "valgrind --error-exitcode=99 --leak-check=full --track-fds=yes"
#   SOCKS_TEST_TIMEOUT   segundos de espera de la carga (por defecto 120; más bajo valgrind)
#   SOCKS_TEST_START_TIMEOUT  segundos para que socks5d arranque (por defecto 60)
#   SOCKS_TEST_KEEP      carpeta donde copiar access.log y socks5d.err al terminar (también si
#                        falla el arranque). Los temporales se borran siempre.
#
# Código de salida: 0 si no falló ningún caso; 1 si alguno falló; 2 si no se pudo empezar.

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
HERE="$ROOT/test/integration"
SERVER="$ROOT/bin/socks5d"
CLIENT="$ROOT/bin/client"
PART=${1:-todo}

for bin in "$SERVER" "$CLIENT"; do
    if [ ! -x "$bin" ]; then
        echo "falta $bin: compilar con make" >&2
        exit 2
    fi
done
if ! command -v python3 >/dev/null 2>&1; then
    echo "falta python3" >&2
    exit 2
fi

if [ -z "${SOCKS_TEST_NS:-}" ] && unshare -rn --mount true 2>/dev/null; then
    exec unshare -rn --mount env SOCKS_TEST_NS=1 sh "$0" "$@"
fi

DNS=
if [ -n "${SOCKS_TEST_NS:-}" ]; then
    # Dentro del espacio aislado: loopback arriba y un resolv.conf propio.
    python3 -I - <<'PY' || exit 2
import fcntl, socket, struct
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
flags = struct.unpack("16sH14s", fcntl.ioctl(s, 0x8913, struct.pack("16sH14s", b"lo", 0, b"")))[1]
fcntl.ioctl(s, 0x8914, struct.pack("16sH14s", b"lo", flags | 1, b""))   # IFF_UP
PY
    RESOLV=$(mktemp "${TMPDIR:-/tmp}/socks_resolv.XXXXXX") || exit 2
    printf 'nameserver 127.0.0.1\noptions timeout:1 attempts:1\n' > "$RESOLV"
    mount --bind "$RESOLV" /etc/resolv.conf || { rm -f "$RESOLV"; exit 2; }
    # El montaje conserva el archivo: el temporal ya no hace falta (R-44).
    rm -f "$RESOLV"
    DNS=--dns
fi

exec python3 -I "$HERE/socks_check.py" --server "$SERVER" --client "$CLIENT" $DNS \
    --only "$PART" --clients "${SOCKS_TEST_CLIENTS:-500}" \
    --load-timeout "${SOCKS_TEST_TIMEOUT:-120}" \
    --start-timeout "${SOCKS_TEST_START_TIMEOUT:-60}" \
    ${SOCKS_TEST_WRAPPER:+--wrapper "$SOCKS_TEST_WRAPPER"} \
    ${SOCKS_TEST_KEEP:+--keep "$SOCKS_TEST_KEEP"}
