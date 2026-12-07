#!/bin/sh
#
# observe.sh - muestrea un proceso durante una corrida de carga (docs/pruebas-de-carga.md §6).
#
#   sudo test/stress/netns.sh exec proxy test/stress/observe.sh <pid> [segundos] > proxy.csv
#
# Va dentro del namespace del proceso: ss y nstat ven solo los sockets de su namespace.
# Una línea por intervalo (hasta que el proceso termina o Ctrl-C):
#   epoch,cpu_pct,rss_kib,fds,tcp_estab,tcp_timewait,listen_overflows,listen_drops
# cpu_pct es el uso del intervalo (100 = un core). Los dos contadores de listen son acumulados.

set -eu

[ $# -ge 1 ] || { echo "uso: $0 <pid> [segundos]" >&2; exit 1; }
PID=$1
INTERVAL=${2:-5}
HZ=$(getconf CLK_TCK)

[ -d "/proc/$PID" ] || { echo "observe.sh: no existe el proceso $PID" >&2; exit 1; }

# utime + stime en ticks; se corta hasta ")" porque el nombre del proceso puede tener espacios.
ticks() {
    sed 's/.*) //' "/proc/$PID/stat" | awk '{ print $12 + $13 }'
}

echo "epoch,cpu_pct,rss_kib,fds,tcp_estab,tcp_timewait,listen_overflows,listen_drops"
prev=$(ticks)
while sleep "$INTERVAL" && [ -d "/proc/$PID" ]; do
    now=$(ticks) || break
    cpu=$(awk -v d=$((now - prev)) -v hz="$HZ" -v s="$INTERVAL" 'BEGIN { printf "%.1f", 100 * d / hz / s }')
    prev=$now
    rss=$(awk '/^VmRSS:/ { print $2 }' "/proc/$PID/status")
    fds=$(ls "/proc/$PID/fd" | wc -l)
    tcp=$(ss -s | sed -n 's/^TCP: .*estab \([0-9]*\),.*timewait \([0-9]*\).*/\1,\2/p')
    lst=$(nstat -asz TcpExtListenOverflows TcpExtListenDrops | awk '
        $1 == "TcpExtListenOverflows" { o = $2 } $1 == "TcpExtListenDrops" { d = $2 }
        END { printf "%d,%d", o, d }')
    echo "$(date +%s),$cpu,$rss,$fds,${tcp:-,},$lst"
done
