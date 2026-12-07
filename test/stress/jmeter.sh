#!/bin/sh
#
# jmeter.sh - escenarios 1, 2, 3, 4 y 7 de docs/pruebas-de-carga.md con JMeter, en el entorno de
# netns.sh (generador, proxy y origen en tres namespaces, con netem).
#
#   test/stress/jmeter.sh --out DIR [escenario]...      escenarios: 1 2 3 4 7 (por defecto 1 2 3 4)
#
# Sin root se relanza dentro de `unshare -rn --mount`: netns.sh arma sus namespaces adentro, sin
# sudo, y todo desaparece al terminar. Cada medición es una corrida directa (línea base) y otra por
# el proxy, con un socks5d nuevo; al final resumen-jmeter.py escribe DIR/resumen.md y sale con 1 si
# algún criterio falla. Detalle en test/stress/README.md.
#
# Variables:
#   JMETER          binario de JMeter 5.6.3 (~/apache-jmeter-5.6.3/bin/jmeter, o jmeter del PATH)
#   DURACION        segundos de cada corrida (180)
#   NETNS_DELAY     demora de netem por namespace (10ms: 20 ms de RTT por tramo)
#   ESC1_PASOS      túneles del escenario 1 ("100 250 500 1000 2000 4000"; corta en el primero que falla)
#   ESC2_TASAS      túneles por segundo del escenario 2 ("50 100 200 400 800"; ídem)
#   ESC3_PASOS      descargas del escenario 3 ("1 10 50 100 250 500")
#   ESC7_DURACION   segundos del escenario 7 (3600)

set -eu

RAIZ=$(cd "$(dirname "$0")/../.." && pwd)
ST="$RAIZ/test/stress"

if [ "$(id -u)" -ne 0 ]; then
    exec unshare -rn --mount sh -c \
        'mount -t tmpfs none /run && mkdir /run/netns && exec "$0" "$@"' "$0" "$@"
fi

die() {
    echo "jmeter.sh: $*" >&2
    exit 2
}

OUT=
while [ $# -gt 0 ]; do
    case $1 in
    --out) [ $# -ge 2 ] || die "falta el directorio de --out"; OUT=$2; shift 2 ;;
    -h | --help) sed -n '3,21p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    -*) die "opción desconocida: $1" ;;
    *) break ;;
    esac
done
[ -n "$OUT" ] || die "uso: $0 --out DIR [1 2 3 4 7]"
[ $# -gt 0 ] || set -- 1 2 3 4
for e in "$@"; do
    case $e in 1 | 2 | 3 | 4 | 7) ;; *) die "escenario desconocido: $e" ;; esac
done

if [ -z "${JMETER:-}" ]; then
    JMETER=$HOME/apache-jmeter-5.6.3/bin/jmeter
    [ -x "$JMETER" ] || JMETER=$(command -v jmeter || true)
fi
[ -x "$JMETER" ] || die "no encuentro JMeter 5.6.3: definir JMETER"
"$JMETER" -v 2>/dev/null | grep -q ' 5\.' || die "$JMETER no es JMeter 5.x (los planes usan Groovy)"
[ -x "$RAIZ/bin/socks5d" ] && [ -x "$RAIZ/bin/client" ] || die "falta compilar: make CFLAGS=\"-O2 -g\""
mkdir -p "$OUT"
[ -z "$(ls -A "$OUT")" ] || die "$OUT no está vacío"
OUT=$(cd "$OUT" && pwd)

DURACION=${DURACION:-180}
export NETNS_DELAY="${NETNS_DELAY-10ms}"
ESC1_PASOS=${ESC1_PASOS:-"100 250 500 1000 2000 4000"}
ESC2_TASAS=${ESC2_TASAS:-"50 100 200 400 800"}
ESC3_PASOS=${ESC3_PASOS:-"1 10 50 100 250 500"}
ESC7_DURACION=${ESC7_DURACION:-3600}

# Regla 3 de pruebas-de-carga.md §2: un core para el proxy y otros para origen y generador.
CPU_PROXY=1
CPU_ORIGEN=2
CPU_GEN="4-$(($(nproc) - 1))"

export HEAP="-Xms1g -Xmx3g"
# Preferencias de Java en un directorio sin espacios: JVM_ARGS se parte en palabras.
PREFS=$(mktemp -d)
export JVM_ARGS="-Djava.util.prefs.userRoot=$PREFS"
# Cada corrida escribe en un disco local y después se copia a OUT. En /mnt/* (disco de Windows en
# WSL) una escritura de access.log puede tardar ~1 s y frenar al proxy entero.
TRABAJO=$(mktemp -d)
SOCKS_USER=juan
SOCKS_PASS=clave
ADMIN="SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=secreto"

ns() {
    sh "$ST/netns.sh" "$@"
}

metrics() {
    # shellcheck disable=SC2086
    printf 'METRICS\n' | ns exec proxy env $ADMIN "$RAIZ/bin/client" 2>/dev/null
}

metric() {
    metrics | awk -v k="$1" '$1 == k { print $2 }'
}

# Muestrea un proceso con observe.sh dentro del namespace donde corre. Sin la función ns: así $!
# es el mismo proceso que termina siendo observe.sh (netns.sh y ip netns exec hacen exec).
observar() {
    sh "$ST/netns.sh" exec "$1" sh "$ST/observe.sh" "$2" 5 > "$3" 2>/dev/null &
    echo $!
}

# Uso de cada núcleo cada 5 s, con irq y softirq (observe.sh solo ve el tiempo del proceso).
# Regla 4: el núcleo del proxy puede estar lleno aunque el proceso no llegue al 100 %.
nucleos() {
    prev=$(grep '^cpu[0-9]' /proc/stat)
    n=$(printf '%s\n' "$prev" | wc -l)
    echo "epoch,proxy_pct,proxy_softirq_pct,origen_pct,generador_pct"
    while sleep 5; do
        cur=$(grep '^cpu[0-9]' /proc/stat)
        printf '%s\n%s\n' "$prev" "$cur" | awk -v n="$n" -v px="$CPU_PROXY" -v org="$CPU_ORIGEN" \
            -v t="$(date +%s)" '
            { tot = 0; for (i = 2; i <= 9; i++) tot += $i
              c = substr($1, 4) + 0; ocio = $5 + $6
              if (NR <= n) { T[c] = tot; O[c] = ocio; S[c] = $8; next }
              dt = tot - T[c]; uso[c] = dt ? 100 * (dt - (ocio - O[c])) / dt : 0
              sirq[c] = dt ? 100 * ($8 - S[c]) / dt : 0 }
            END { g = 0; for (c = 4; c < n; c++) g += uso[c]
                  printf "%s,%.1f,%.1f,%.1f,%.1f\n", t, uso[px], sirq[px], uso[org], g }'
        prev=$cur
    done
}

# guardar DIR NOMBRE: copia una corrida terminada de TRABAJO a OUT.
guardar() {
    mkdir -p "$OUT/$2"
    cp -r "$1" "$OUT/$2/"
    rm -rf "$1"
}

PROXY_PID=
ORIGEN_PID=

arrancar_proxy() {
    dir=$1
    (cd "$dir" && exec sh "$ST/netns.sh" exec proxy env $ADMIN taskset -c "$CPU_PROXY" \
        "$RAIZ/bin/socks5d" -u "$SOCKS_USER:$SOCKS_PASS" > socks5d.out 2>&1) &
    PROXY_LANZADOR=$!
    i=0
    until metrics > /dev/null; do
        i=$((i + 1))
        [ $i -le 50 ] || die "socks5d no arrancó (ver $dir/socks5d.out)"
        sleep 0.1
    done
    PROXY_PID=$(pgrep -n -x socks5d)
}

parar_proxy() {
    dir=$1
    i=0
    while [ "$(metric conns_current)" != 0 ] && [ $i -lt 30 ]; do
        sleep 1
        i=$((i + 1))
    done
    metrics > "$dir/metrics-drenado.txt" || true
    ls "/proc/$PROXY_PID/fd" | wc -l > "$dir/fds-drenado.txt"
    awk '/^VmRSS:/ { print $2 }' "/proc/$PROXY_PID/status" > "$dir/rss-drenado.txt"
    kill -TERM "$PROXY_PID"
    set +e
    wait "$PROXY_LANZADOR"
    echo $? > "$dir/socks5d-salida.txt"
    set -e
}

# jmeter_corrida DIR PLAN directo|proxy [-Jprop=valor]...: una corrida de JMeter en el generador.
jmeter_corrida() {
    dir=$1
    plan=$2
    modo=$3
    shift 3
    socks=
    [ "$modo" = proxy ] && socks="-DsocksProxyHost=10.0.0.2 -DsocksProxyPort=1080"
    # shellcheck disable=SC2086
    ns exec gen taskset -c "$CPU_GEN" \
        "$JMETER" -n -t "$ST/jmeter/$plan.jmx" -l "$dir/resultados.jtl" -j "$dir/jmeter.log" \
        $socks -Jsocks_user=$SOCKS_USER -Jsocks_pass=$SOCKS_PASS -Jtcp.eolByte=10 \
        -Jjmeter.save.saveservice.output_format=csv -Jduration="$DURACION" "$@" \
        > "$dir/jmeter.out" 2>&1 &
    jm=$!
    sleep 3
    gen_pid=$(pgrep -n -f ApacheJMeter.jar || true)
    obs_gen=
    [ -n "$gen_pid" ] && obs_gen=$(observar gen "$gen_pid" "$dir/generador.csv")
    set +e
    wait "$jm"
    echo $? > "$dir/jmeter-salida.txt"
    set -e
    [ -z "$obs_gen" ] || kill "$obs_gen" 2>/dev/null || true
}

# medir NOMBRE PLAN MODOS [-Jprop=valor]...: MODOS es "directo proxy", "directo" o "proxy".
medir() {
    nombre=$1
    plan=$2
    modos=$3
    shift 3
    for modo in $modos; do
        dir="$TRABAJO/$modo"
        mkdir -p "$dir"
        printf '%s\n' "$plan" "$@" > "$dir/parametros.txt"
        echo "$(date +%T) $nombre $modo"
        obs_org=$(observar origin "$ORIGEN_PID" "$dir/origen.csv")
        nucleos > "$dir/nucleos.csv" &
        obs_cpu=$!
        if [ "$modo" = proxy ]; then
            arrancar_proxy "$dir"
            metrics > "$dir/metrics-antes.txt"
            ls "/proc/$PROXY_PID/fd" | wc -l > "$dir/fds-antes.txt"
            awk '/^VmRSS:/ { print $2 }' "/proc/$PROXY_PID/status" > "$dir/rss-antes.txt"
            obs_px=$(observar proxy "$PROXY_PID" "$dir/proxy.csv")
            jmeter_corrida "$dir" "$plan" "$modo" "$@"
            metrics > "$dir/metrics-despues.txt"
            parar_proxy "$dir"
            kill "$obs_px" 2>/dev/null || true
        else
            jmeter_corrida "$dir" "$plan" "$modo" "$@"
        fi
        kill "$obs_org" "$obs_cpu" 2>/dev/null || true
        guardar "$dir" "$nombre"
        # Que el TIME_WAIT de una corrida no le quite puertos a la siguiente.
        sleep 5
    done
}

aprobado() {
    python3 "$ST/resumen-jmeter.py" --medicion "$OUT/$1" > /dev/null
}

esc1() {
    for n in $ESC1_PASOS; do
        medir "esc1-$n" concurrencia "directo proxy" -Jthreads="$n" -Jrampup=30
        aprobado "esc1-$n" || { echo "escenario 1: $n túneles no aprueba; no sigo"; break; }
    done
}

esc2() {
    for r in $ESC2_TASAS; do
        # Hilos de sobra: cada túnel tarda ~140 ms por el proxy con 20 ms de RTT por tramo.
        h=$((r / 2 > 50 ? r / 2 : 50))
        medir "esc2-$r" tasa "directo proxy" -Jrate="$r" -Jthreads="$h" -Jrampup=10
        aprobado "esc2-$r" || { echo "escenario 2: $r túneles/s no aprueba; no sigo"; break; }
    done
}

esc3() {
    for n in $ESC3_PASOS; do
        # Que cada descarga dure ~10 s (a ~900 MiB/s en total): con 100 MiB y 500 descargas
        # tardaría más que el plazo de JMeter y se mediría el plazo, no el proxy.
        if [ "$n" -le 50 ]; then t=100M; elif [ "$n" -le 100 ]; then t=50M
        elif [ "$n" -le 250 ]; then t=20M; else t=10M; fi
        medir "esc3-$n" throughput "directo proxy" -Jthreads="$n" -Jrampup=10 \
            -Jdownload_path="/$t.bin"
    done
}

esc4() {
    medir esc4-con-descargas justicia "directo proxy" -Jbg_threads=100 -Jecho_threads=20
    medir esc4-sin-descargas justicia proxy -Jbg_threads=0 -Jecho_threads=20
}

esc7() {
    # 500 túneles largos (concurrencia) y, a la vez, 50 túneles cortos por segundo (tasa): así
    # hay altas y bajas todo el tiempo, que es donde aparece una fuga.
    # jmeter_corrida y parar_proxy usan la variable dir: el directorio del escenario va en d7.
    d7="$TRABAJO/proxy"
    mkdir -p "$d7/largos" "$d7/cortos"
    printf '%s\n' "concurrencia -Jthreads=500 + tasa -Jrate=50" "-Jduration=$ESC7_DURACION" \
        > "$d7/parametros.txt"
    echo "$(date +%T) esc7 proxy ($ESC7_DURACION s)"
    obs_org=$(observar origin "$ORIGEN_PID" "$d7/origen.csv")
    nucleos > "$d7/nucleos.csv" &
    obs_cpu=$!
    arrancar_proxy "$d7"
    metrics > "$d7/metrics-antes.txt"
    ls "/proc/$PROXY_PID/fd" | wc -l > "$d7/fds-antes.txt"
    awk '/^VmRSS:/ { print $2 }' "/proc/$PROXY_PID/status" > "$d7/rss-antes.txt"
    obs_px=$(observar proxy "$PROXY_PID" "$d7/proxy.csv")
    jmeter_corrida "$d7/largos" concurrencia proxy -Jthreads=500 -Jrampup=30 \
        -Jduration="$ESC7_DURACION" &
    largos=$!
    sleep 10
    jmeter_corrida "$d7/cortos" tasa proxy -Jrate=50 -Jthreads=50 -Jrampup=10 \
        -Jduration="$((ESC7_DURACION - 10))"
    wait "$largos" || true
    metrics > "$d7/metrics-despues.txt"
    parar_proxy "$d7"
    kill "$obs_px" "$obs_org" "$obs_cpu" 2>/dev/null || true
    guardar "$d7" esc7
}

limpiar() {
    ns down 2>/dev/null || true
    rm -rf "$PREFS" "$TRABAJO"
}
trap limpiar EXIT
trap 'exit 130' INT TERM

{
    echo "commit: $(git -C "$RAIZ" rev-parse --short HEAD 2>/dev/null || echo '?')"
    echo "fecha: $(date -Iseconds)"
    echo "kernel: $(uname -r)"
    echo "cpu: $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | sed 's/^ //') ($(nproc) cores)"
    echo "jmeter: $("$JMETER" -v 2>/dev/null | grep -o ' 5\.[0-9.]*' | head -1)"
    echo "java: $(java -version 2>&1 | head -1)"
    echo "duracion: $DURACION"
    echo "netns_delay: $NETNS_DELAY"
    echo "cores: proxy $CPU_PROXY, origen $CPU_ORIGEN, generador $CPU_GEN"
    echo "escenarios: $*"
} > "$OUT/lote.txt"

ns up > "$OUT/netns.txt"
ns exec origin taskset -c "$CPU_ORIGEN" python3 "$ST/origen.py" --host 10.0.0.3 \
    > "$OUT/origen.out" 2>&1 &
sleep 1
ORIGEN_PID=$(pgrep -n -f "$ST/origen.py")

for e in "$@"; do
    "esc$e"
done

python3 "$ST/resumen-jmeter.py" "$OUT"
