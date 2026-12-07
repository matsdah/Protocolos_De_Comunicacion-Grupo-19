#!/bin/sh
#
# corridas-finales.sh - corridas de los escenarios 5 y 6 para el informe (regla 7 de
# docs/pruebas-de-carga.md): N corridas, cada una con su calentamiento.
#
#   test/stress/corridas-finales.sh [--corridas N] [--duracion S] [--calentamiento S] --out DIR
#
# Por defecto: 5 corridas de 150 s por fase; en cada corrida, antes de cada escenario, 15 s de ecos
# directos y 15 s por el proxy que se descartan (calientan los procesos de esa corrida, que son
# propios: R-58). La carga es la de escenarios.py por defecto y se pasa explícita: 50 clientes de
# eco cada 0,1 s, 50 que no leen, 64 consultas de 3 s.
#
# DIR tiene que no existir o estar vacío: cada lote tiene su directorio (R-57). Se reserva de forma
# atómica con `mkdir DIR/.reserva` antes de escribir nada: si dos lanzadores usan el mismo DIR, solo
# uno lo crea y el otro termina con 2 (R-59). Ahí quedan lote.json
# (commit, fecha y parámetros) y DIR/corrida-K/ (escenarios.json, access.log, socks5d.err,
# salida.log y codigo). Al final, test/stress/resumen-corridas.py arma DIR/resumen.md y
# DIR/resumen.json con exactamente las N corridas del lote.
#
# Requiere el proxy compilado para medir: make clean && make CFLAGS="-O2 -g". Con los valores por
# defecto tarda unos 95 minutos. No correr otras pruebas en la misma máquina mientras tanto.
#
# Código de salida: el de resumen-corridas.py (0 si las N corridas son válidas y dan OK; 1 si no);
# 2 si no se pudo empezar.

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
N=5
DUR=150
WARM=15
ECOS=50
PERIODO=0.1
NO_LEEN=50
CONSULTAS=64
DEMORA=3.0
OUT=
while [ $# -gt 0 ]; do
    case "$1" in
        --corridas) N=$2; shift 2 ;;
        --duracion) DUR=$2; shift 2 ;;
        --calentamiento) WARM=$2; shift 2 ;;
        --out) OUT=$2; shift 2 ;;
        *) echo "opción desconocida: $1" >&2; exit 2 ;;
    esac
done
[ -n "$OUT" ] || { echo "falta --out DIR" >&2; exit 2; }
mkdir -p "$OUT" || exit 2
# Reserva atómica: mkdir falla si .reserva ya existe, así que de dos lanzadores solo uno sigue.
if ! mkdir "$OUT/.reserva" 2>/dev/null; then
    echo "$OUT ya es (o está siendo) el directorio de otro lote: cada lote va en un directorio nuevo (R-57, R-59)" >&2
    exit 2
fi
if [ -n "$(ls -A "$OUT" | grep -vx '.reserva')" ]; then
    rmdir "$OUT/.reserva"
    echo "$OUT no está vacío: cada lote va en un directorio nuevo (R-57)" >&2
    exit 2
fi
echo "$$ $(date -u +%Y-%m-%dT%H:%M:%SZ)" > "$OUT/.reserva/lanzador"
OUT=$(cd "$OUT" && pwd)

COMMIT=$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo "?")
python3 -I - "$OUT/lote.json" "$COMMIT" "$N" "$DUR" "$WARM" "$ECOS" "$PERIODO" "$NO_LEEN" "$CONSULTAS" "$DEMORA" <<'PY' || exit 2
import json, sys, time
out, commit, n, dur, warm, ecos, periodo, no_leen, consultas, demora = sys.argv[1:]
json.dump({"commit": commit, "fecha_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
           "corridas": int(n),
           "parametros": {"duracion": float(dur), "calentamiento": float(warm), "ecos": int(ecos),
                          "periodo": float(periodo), "no_leen": int(no_leen),
                          "consultas": int(consultas), "demora": float(demora)}},
          open(out, "w"), indent=2)
PY

k=1
while [ "$k" -le "$N" ]; do
    echo "== corrida $k de $N: $DUR s por fase, $WARM s de calentamiento"
    mkdir "$OUT/corrida-$k" || exit 2
    "$HERE/escenarios.sh" todo --duracion "$DUR" --calentamiento "$WARM" --ecos "$ECOS" \
        --periodo "$PERIODO" --no-leen "$NO_LEEN" --consultas "$CONSULTAS" --demora "$DEMORA" \
        --out "$OUT/corrida-$k" > "$OUT/corrida-$k/salida.log" 2>&1
    echo "$?" > "$OUT/corrida-$k/codigo"
    grep -E '^RESULTADO' "$OUT/corrida-$k/salida.log" | sed 's/^/   /'
    k=$((k + 1))
done

exec python3 -I "$HERE/resumen-corridas.py" "$OUT"
