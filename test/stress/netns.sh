#!/bin/sh
#
# netns.sh - entorno de las pruebas de carga (docs/pruebas-de-carga.md §3): generador, proxy y
# origen en tres network namespaces unidos por un bridge.
#
#   sudo test/stress/netns.sh up                          crea el entorno
#   sudo test/stress/netns.sh exec <gen|proxy|origin> <comando>...
#   sudo test/stress/netns.sh down                        lo borra (mata lo que quede adentro)
#   sudo test/stress/netns.sh status
#
# Direcciones (/16): gen 10.0.0.1 (+ 10.0.1.1..N), proxy 10.0.0.2, origin 10.0.0.3 (+ 10.0.3.1..N);
# en IPv6, fd00::1, fd00::2 y fd00::3. Las IPs extra evitan agotar los puertos efímeros.
#
# Variables:
#   NETNS_DELAY       demora de netem al salir de cada namespace (p. ej. 10ms: RTT de 40 ms de
#                     punta a punta pasando por el proxy). Vacío: sin demora.
#   NETNS_GEN_IPS     IPs extra del generador (4)
#   NETNS_ORIGIN_IPS  IPs extra del origen (4)
#   NETNS_NOFILE      ulimit -n de los comandos de exec (65536)
#   NETNS_PREFIX      prefijo de los namespaces (estoi)
#
# exec corre como root y sudo descarta el entorno: pasar variables con `sudo env A=B ...`.

set -eu

P=${NETNS_PREFIX:-estoi}
DELAY=${NETNS_DELAY:-}
GEN_IPS=${NETNS_GEN_IPS:-4}
ORIGIN_IPS=${NETNS_ORIGIN_IPS:-4}
NOFILE=${NETNS_NOFILE:-65536}
ROLES="gen proxy origin"

# El bridge va en un namespace propio: así no lo filtran las reglas de iptables del host (Docker).
BR="$P-br"

die() {
    echo "netns.sh: $*" >&2
    exit 1
}

host_id() {
    case $1 in
    gen) echo 1 ;;
    proxy) echo 2 ;;
    origin) echo 3 ;;
    *) die "rol desconocido: $1 (gen, proxy u origin)" ;;
    esac
}

in_ns() {
    ns=$1
    shift
    ip netns exec "$ns" "$@"
}

up() {
    [ -e "/run/netns/$BR" ] && die "el entorno ya existe; borrarlo con: $0 down"

    ip netns add "$BR"
    ip -n "$BR" link add br0 type bridge
    ip -n "$BR" link set br0 up

    for role in $ROLES; do
        ns="$P-$role"
        id=$(host_id "$role")
        ip netns add "$ns"
        ip -n "$ns" link set lo up
        ip link add "v-$role" netns "$BR" type veth peer name eth0 netns "$ns"
        ip -n "$BR" link set "v-$role" master br0 up
        ip -n "$ns" addr add "10.0.0.$id/16" dev eth0
        ip -n "$ns" addr add "fd00::$id/64" dev eth0 nodad
        ip -n "$ns" link set eth0 up

        # Estos sysctl son por namespace: no tocan al host.
        in_ns "$ns" sysctl -qw net.ipv4.ip_local_port_range="1024 65535"
        in_ns "$ns" sysctl -qw net.ipv4.tcp_tw_reuse=1
        in_ns "$ns" sysctl -qw net.core.somaxconn=4096

        if [ -n "$DELAY" ]; then
            # limit alto: con demora se encolan muchos paquetes y el default (1000) los descarta.
            in_ns "$ns" tc qdisc add dev eth0 root netem delay "$DELAY" limit 100000
        fi
    done

    i=1
    while [ "$i" -le "$GEN_IPS" ]; do
        ip -n "$P-gen" addr add "10.0.1.$i/16" dev eth0
        i=$((i + 1))
    done
    i=1
    while [ "$i" -le "$ORIGIN_IPS" ]; do
        ip -n "$P-origin" addr add "10.0.3.$i/16" dev eth0
        i=$((i + 1))
    done

    # El bridge tarda en pasar a forwarding; se espera a que el generador llegue a los otros dos.
    for dst in 10.0.0.2 10.0.0.3; do
        in_ns "$P-gen" ping -q -c 1 -W 5 "$dst" >/dev/null || die "sin conectividad hacia $dst"
    done
    status
}

down() {
    for ns in "$P-gen" "$P-proxy" "$P-origin" "$BR"; do
        [ -e "/run/netns/$ns" ] || continue
        pids=$(ip netns pids "$ns")
        [ -n "$pids" ] && kill $pids 2>/dev/null || true
        ip netns del "$ns"
    done
}

status() {
    for role in $ROLES; do
        ns="$P-$role"
        if [ ! -e "/run/netns/$ns" ]; then
            echo "$ns: no existe"
            continue
        fi
        echo "$ns:"
        ip -n "$ns" -br addr show dev eth0 | awk '{ for (i = 3; i <= NF; i++) print "  " $i }'
        in_ns "$ns" tc qdisc show dev eth0 | grep netem | sed 's/^/  /' || true
        printf '  procesos: %s\n' "$(ip netns pids "$ns" | wc -l)"
    done
}

run() {
    [ $# -ge 2 ] || die "uso: $0 exec <gen|proxy|origin> <comando>..."
    role=$1
    shift
    host_id "$role" >/dev/null
    [ -e "/run/netns/$P-$role" ] || die "no existe $P-$role: correr $0 up"
    exec ip netns exec "$P-$role" sh -c 'ulimit -n "$0" || exit 1; exec "$@"' "$NOFILE" "$@"
}

[ $# -ge 1 ] || die "uso: $0 up | down | status | exec <rol> <comando>..."
cmd=$1
shift
[ "$(id -u)" -eq 0 ] || die "hace falta root (sudo)"
case $cmd in
up) up ;;
down) down ;;
status) status ;;
exec) run "$@" ;;
*) die "comando desconocido: $cmd" ;;
esac
