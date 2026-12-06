#!/usr/bin/env python3
"""
resumen-corridas.py - resume un lote de test/stress/corridas-finales.sh.

Uso: python3 -I test/stress/resumen-corridas.py DIR

DIR es el directorio de un lote: tiene lote.json (commit, cantidad de corridas y parámetros) y
corrida-1 … corrida-N. Se resumen exactamente esas N corridas (R-57): otra carpeta corrida-* que esté
ahí no cuenta, y una corrida que falta cuenta como fallida.

Una corrida es válida solo si terminó con código 0, socks5d terminó con 0, su JSON tiene las cinco
fases medidas con n, previstos y errores enteros (n > 0, errores 0) y p50, p95 y p99 numéricos y
finitos, y su commit y sus parámetros de carga son los del lote. Si no, se marca FALLA con el motivo.
Un JSON vacío o que no es un objeto no es una corrida. lote.json tiene que pedir un entero positivo de
corridas (R-59).

Escribe DIR/resumen.md y DIR/resumen.json: una fila por corrida y fase (ecos, errores, p50, p95, p99),
la mediana de p50, p95 y p99 por fase (sobre las corridas válidas, y se dice cuántas son), y la CPU y la
memoria de cada proceso (alcance: el escenario completo, incluida su línea base directa).
Código 0 si las N corridas son válidas; 1 si alguna no lo es; 2 si DIR no es un lote.
"""

import json
import math
import os
import statistics
import sys

PHASES = [("escenario_5", "directo", "5 · directo"), ("escenario_5", "por_el_proxy", "5 · por el proxy"),
          ("escenario_6", "directo", "6 · directo"), ("escenario_6", "fase_a", "6 · fase A"),
          ("escenario_6", "fase_b", "6 · fase B")]
FIELDS = ("n", "previstos", "errores", "p50_ms", "p95_ms", "p99_ms")
PARAMS = ("duracion", "calentamiento", "ecos", "periodo", "no_leen", "consultas", "demora")
PROCS = ("proxy", "generador", "origen", "dns")


def read_json(path):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def is_int(x):
    return isinstance(x, int) and not isinstance(x, bool)


def is_finite(x):
    return (isinstance(x, (int, float)) and not isinstance(x, bool)) and math.isfinite(x)


def check(k, d, lote):
    """(fila, motivos): la fila con los datos que haya; motivos vacío si la corrida es válida. Todas
    las comprobaciones corren siempre, también con un JSON vacío (R-59)."""
    why = []
    try:
        with open(os.path.join(d, "codigo")) as f:
            code = int(f.read().strip())
    except (OSError, ValueError):
        code = None
    j = read_json(os.path.join(d, "escenarios.json"))
    if not os.path.isdir(d):
        why.append("falta la carpeta")
    if code != 0:
        why.append("código %s" % code)
    if j is None:
        why.append("sin escenarios.json")
        j = {}
    elif not isinstance(j, dict) or not j:
        why.append("escenarios.json vacío o no es un objeto")
        j = {}
    if j.get("socks5d_salida") != 0:
        why.append("socks5d terminó con %s" % j.get("socks5d_salida"))
    row = {"corrida": "corrida-%d" % k, "codigo": code, "socks5d_salida": j.get("socks5d_salida"),
           "fases": {}}
    for esc, ph, label in PHASES:
        e = j.get(esc) if isinstance(j.get(esc), dict) else {}
        s = e.get(ph) if isinstance(e.get(ph), dict) else {}
        f = {x: s.get(x) for x in FIELDS}
        row["fases"][label] = f
        bad = [x for x in ("n", "previstos", "errores") if not is_int(f[x]) or f[x] < 0]
        bad += [x for x in ("p50_ms", "p95_ms", "p99_ms") if not is_finite(f[x])]
        if bad:
            why.append("fase «%s»: %s faltan o no son válidos" % (label, ", ".join(bad)))
        elif f["n"] == 0 or f["errores"] != 0:
            why.append("fase «%s»: n %s, errores %s" % (label, f["n"], f["errores"]))
    commit = (j.get("entorno") or {}).get("commit") if isinstance(j.get("entorno"), dict) else None
    if commit != lote["commit"]:
        why.append("commit %s, el lote es %s" % (commit, lote["commit"]))
    params = j.get("parametros") if isinstance(j.get("parametros"), dict) else {}
    for p in PARAMS:
        if params.get(p) != lote["parametros"].get(p):
            why.append("%s=%s, el lote usa %s" % (p, params.get(p), lote["parametros"].get(p)))
    def obj(x):
        return x if isinstance(x, dict) else {}

    e5, e6 = obj(j.get("escenario_5")), obj(j.get("escenario_6"))
    row["rss_max_MiB_5"] = round(e5["rss_max_B"] / 2**20, 2) if is_finite(e5.get("rss_max_B")) else None
    row["cpu_pct"] = {}
    for esc, e in (("5", e5), ("6", e6)):
        cpu = obj(obj(e.get("sistema")).get("cpu_por_proceso"))
        row["cpu_pct"][esc] = {p: obj(cpu.get(p)).get("cpu_pct") for p in PROCS}
    row["pendientes_al_drenar"] = e6.get("pendientes_al_drenar")
    row["veredicto"] = "OK" if not why else "FALLA"
    row["motivos"] = why
    return row, why


def med(values):
    v = [x for x in values if is_finite(x)]
    return round(statistics.median(v), 2) if v else None


def main(out):
    lote = read_json(os.path.join(out, "lote.json"))
    ok_lote = (isinstance(lote, dict) and is_int(lote.get("corridas")) and lote["corridas"] > 0
               and isinstance(lote.get("parametros"), dict) and isinstance(lote.get("commit"), str)
               and all(p in lote["parametros"] for p in PARAMS))
    if not ok_lote:
        print("%s no es un lote de corridas-finales.sh: lote.json falta, está incompleto o no pide un "
              "entero positivo de corridas" % out)
        print("RESULTADO: NO ES UN LOTE")
        return 2
    n = int(lote["corridas"])
    rows = [check(k, os.path.join(out, "corrida-%d" % k), lote)[0] for k in range(1, n + 1)]
    extra = sorted(x for x in os.listdir(out) if x.startswith("corrida-")
                   and x not in {"corrida-%d" % k for k in range(1, n + 1)})
    valid = [r for r in rows if r["veredicto"] == "OK"]
    failed = [r for r in rows if r["veredicto"] != "OK"]

    medians = {}
    for _, _, label in PHASES:
        medians[label] = {q: med(r["fases"][label][q] for r in valid) for q in ("p50_ms", "p95_ms", "p99_ms")}
        medians[label]["corridas_validas"] = len(valid)

    env = next(((read_json(os.path.join(out, r["corrida"], "escenarios.json")) or {}).get("entorno")
                for r in valid), {}) or {}
    summary = {"lote": lote, "corridas": rows, "medianas": medians,
               "fallidas": [r["corrida"] for r in failed], "carpetas_ajenas_al_lote": extra,
               "entorno": env}
    with open(os.path.join(out, "resumen.json"), "w") as f:
        json.dump(summary, f, indent=2, ensure_ascii=False)

    p = lote["parametros"]
    L = ["# Escenarios 5 y 6: lote de %d corridas" % n, ""]
    L.append("Lote: commit %s, %s. Por corrida: %s s por fase y %s s de calentamiento antes de cada "
             "escenario; %s clientes de eco cada %s s, %s que no leen, %s consultas de %s s." % (
                 lote["commit"], lote.get("fecha_utc"), p["duracion"], p["calentamiento"], p["ecos"],
                 p["periodo"], p["no_leen"], p["consultas"], p["demora"]))
    if env:
        L.append("Entorno: kernel %s, %s CPU (%s), Python %s." % (
            env.get("kernel"), env.get("cpus"), env.get("cpu"), env.get("python")))
    L.append("")
    if failed:
        L.append("**Corridas no válidas: %s.** Las medianas usan solo las %d válidas." % (
            "; ".join("%s (%s)" % (r["corrida"], ", ".join(r["motivos"])) for r in failed), len(valid)))
    else:
        L.append("Las %d corridas son válidas y dieron `RESULTADO: OK`." % n)
    if extra:
        L.append("Carpetas que no son del lote y no se usaron: %s." % ", ".join(extra))
    L += ["", "| Corrida | Veredicto | Fase | Ecos (n / previstos) | Errores | p50 ms | p95 ms | p99 ms |",
          "|---|---|---|---|---|---|---|---|"]
    for r in rows:
        for _, _, label in PHASES:
            f = r["fases"][label]
            L.append("| %s | %s | %s | %s / %s | %s | %s | %s | %s |" % (
                r["corrida"], r["veredicto"], label, f["n"], f["previstos"], f["errores"],
                f["p50_ms"], f["p95_ms"], f["p99_ms"]))
    L += ["", "| Fase | Mediana p50 ms | Mediana p95 ms | Mediana p99 ms | Corridas válidas |",
          "|---|---|---|---|---|"]
    for _, _, label in PHASES:
        m = medians[label]
        L.append("| %s | %s | %s | %s | %d de %d |" % (label, m["p50_ms"], m["p95_ms"], m["p99_ms"],
                                                     m["corridas_validas"], n))
    L += ["", "CPU por proceso, en % de un core, durante cada escenario completo (incluida su línea base "
          "directa); el generador es el proceso de escenarios.py.", "",
          "| Corrida | Escenario | proxy | generador | origen | dns | VmRSS máx. del proxy MiB | Pendientes al drenar |",
          "|---|---|---|---|---|---|---|---|"]
    for r in rows:
        for esc in ("5", "6"):
            c = r["cpu_pct"][esc]
            L.append("| %s | %s | %s | %s | %s | %s | %s | %s |" % (
                r["corrida"], esc, c["proxy"], c["generador"], c["origen"], c["dns"],
                r["rss_max_MiB_5"] if esc == "5" else "-",
                r["pendientes_al_drenar"] if esc == "6" else "-"))
    with open(os.path.join(out, "resumen.md"), "w") as f:
        f.write("\n".join(L) + "\n")
    print("\n".join(L))
    print("\nRESULTADO: %s" % ("OK" if not failed else "FALLA (%d de %d no válidas)" % (len(failed), n)))
    return 0 if not failed else 1


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(2)
    sys.exit(main(sys.argv[1]))
