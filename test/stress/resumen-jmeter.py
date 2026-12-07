#!/usr/bin/env python3
"""
resumen-jmeter.py - resume un lote de test/stress/jmeter.sh y aplica los criterios de
docs/pruebas-de-carga.md §5 (fijados antes de medir).

  python3 test/stress/resumen-jmeter.py DIR              escribe DIR/resumen.md; sale con 1 si algo falla
  python3 test/stress/resumen-jmeter.py --medicion DIR   un escalón (DIR/esc1-500, ...): 0 aprueba, 1 no

Criterios:
  1  0 errores y p99 de los ecos por el proxy <= p99 directo + 100 ms. La primera muestra de cada
     túnel incluye el establecimiento (con el proxy: saludo, autenticación y CONNECT) y se informa
     aparte: no es la latencia de un túnel abierto.
  2  0 errores, al menos el 95 % de la tasa pedida (regla 5) y p99 por el proxy <= p99 por el proxy
     del primer escalón + 100 ms (contra el directo no: el handshake suma RTT por diseño). Si la
     línea base no llega a la tasa, el proxy tiene que lograr el 95 % de lo que logró ella.
  3  0 errores; throughput informativo.
  4  0 errores en los ecos y p99 del eco con descargas <= p99 sin descargas + 100 ms (ambos por el proxy).
  7  0 errores, 0 conexiones al final, los descriptores vuelven al valor inicial y VmRSS no crece en
     régimen (mediana del último décimo - mediana del segundo décimo <= 5 MiB).
Contraste (regla 6): túneles según JMeter contra tunnels_total del proxy; si no cuadran, falla.
Cierre del proxy (R-63), en todos los escenarios: jmeter.sh tiene que confirmar conns_current 0
antes de parar el proxy. Si quedaron conexiones, falla; si no se pudo confirmar (sin respuesta de
METRICS, drenado-fallido.txt), la corrida NO CONCLUYE. Falla también si socks5d no salió con 0 o
si hizo falta más que la primera señal para que terminara; sin código de salida, NO CONCLUYE.
Métricas de antes y después (R-63): si alguna consulta falló (consultas-fallidas.txt) o a una
captura le falta conns_total, la corrida NO CONCLUYE; los contrastes usan solo contadores que
están en las dos capturas.
Si la línea base (directo) tiene errores, no alcanza la tasa o JMeter falla, el escalón NO CONCLUYE:
el límite es del entorno (regla 2) y no se compara contra él.
Solo biblioteca estándar.
"""

import csv
import math
import os
import re
import statistics
import sys

UMBRAL_MS = 100
TASA_MIN = 0.95
RSS_MAX_KIB = 5 * 1024
SETUP = "Authenticator SOCKS"
OK, FALLA, NO_CONCLUYE = "OK", "FALLA", "NO CONCLUYE"


def pct(values, p):
    if not values:
        return float("nan")
    v = sorted(values)
    return v[max(0, math.ceil(p / 100 * len(v)) - 1)]


def leer_jtl(path):
    if not os.path.exists(path):
        return []
    with open(path, newline="", encoding="utf-8", errors="replace") as f:
        return [r for r in csv.DictReader(f) if r.get("label") != SETUP]


def leer_csv(path):
    if not os.path.exists(path):
        return []
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def leer_metrics(path):
    m = {}
    if os.path.exists(path):
        for line in open(path):
            p = line.split()
            if len(p) == 2 and p[1].isdigit():
                m[p[0]] = int(p[1])
    return m


def leer_texto(path):
    try:
        return open(path).read().strip() or None
    except OSError:
        return None


def leer_int(path):
    try:
        return int(open(path).read().split()[0])
    except (OSError, ValueError, IndexError):
        return None


def cpu(rows):
    vals = [float(r["cpu_pct"]) for r in rows if r.get("cpu_pct")]
    if not vals:
        return None
    return {"max": max(vals), "media": statistics.mean(vals)}


def stats(samples):
    el = [int(r["elapsed"]) for r in samples]
    return {"n": len(samples), "err": sum(r["success"] != "true" for r in samples),
            "p50": pct(el, 50), "p95": pct(el, 95), "p99": pct(el, 99)}


def ventana_s(samples):
    if not samples:
        return 0
    ini = min(int(r["timeStamp"]) for r in samples)
    fin = max(int(r["timeStamp"]) + int(r["elapsed"]) for r in samples)
    return max((fin - ini) / 1000, 1e-3)


def corrida(d):
    """Lo medido en una corrida (DIR/<medición>/<directo|proxy>[/largos|cortos])."""
    rows = leer_jtl(os.path.join(d, "resultados.jtl"))
    por = {}
    for r in rows:
        por.setdefault(r["label"], []).append(r)
    c = {"labels": {}, "gen": cpu(leer_csv(os.path.join(d, "generador.csv"))),
         "jmeter_salida": leer_int(os.path.join(d, "jmeter-salida.txt"))}
    for label, s in por.items():
        e = {"todas": stats(s), "ventana_s": ventana_s(s)}
        # Los planes de eco reutilizan la conexión: la primera muestra de cada hilo es la que abre
        # el túnel. Connect > 0 no sirve: a veces vale 1 ms en una conexión ya abierta.
        primeras, est, abiertos = set(), [], []
        for r in sorted(s, key=lambda r: int(r["timeStamp"])):
            if r["threadName"] in primeras:
                abiertos.append(r)
            else:
                primeras.add(r["threadName"])
                est.append(r)
        e["establecimiento"] = stats(est)
        e["abiertos"] = stats(abiertos)
        if label.startswith("descarga"):
            ok = [r for r in s if r["success"] == "true"]
            e["bytes"] = sum(int(r["bytes"]) for r in ok)
            tasas = [int(r["bytes"]) / max(int(r["elapsed"]), 1) * 1000 / 2**20 for r in ok]
            e["por_tunel_mib_s"] = ({"min": min(tasas), "mediana": statistics.median(tasas),
                                     "max": max(tasas)} if tasas else None)
        c["labels"][label] = e
    return c


def proxy_extra(d):
    antes = leer_metrics(os.path.join(d, "metrics-antes.txt"))
    despues = leer_metrics(os.path.join(d, "metrics-despues.txt"))
    capturas = []
    for nombre, m in (("metrics-antes", antes), ("metrics-despues", despues)):
        if "conns_total" not in m:
            capturas.append(f"{nombre}.txt sin métricas")
    dren = leer_metrics(os.path.join(d, "metrics-drenado.txt"))
    px = leer_csv(os.path.join(d, "proxy.csv"))
    nucleos = leer_csv(os.path.join(d, "nucleos.csv"))
    rss = [int(r["rss_kib"]) for r in px if r.get("rss_kib")]
    return {
        # Solo los contadores que están en las dos capturas: sin la de antes, el delta no es tal.
        "delta": {k: despues[k] - antes[k] for k in despues if k in antes},
        "capturas_fallidas": (capturas
                              + (leer_texto(os.path.join(d, "consultas-fallidas.txt")) or "")
                              .splitlines()),
        "drenado": dren,
        "fds_antes": leer_int(os.path.join(d, "fds-antes.txt")),
        "fds_drenado": leer_int(os.path.join(d, "fds-drenado.txt")),
        "rss_antes": leer_int(os.path.join(d, "rss-antes.txt")),
        "rss_drenado": leer_int(os.path.join(d, "rss-drenado.txt")),
        "rss": rss,
        "cpu": cpu(px),
        "origen": cpu(leer_csv(os.path.join(d, "origen.csv"))),
        "nucleo": cpu([{"cpu_pct": r["proxy_pct"]} for r in nucleos]),
        "softirq": cpu([{"cpu_pct": r["proxy_softirq_pct"]} for r in nucleos]),
        "salida": leer_int(os.path.join(d, "socks5d-salida.txt")),
        "drenado_fallido": leer_texto(os.path.join(d, "drenado-fallido.txt")),
        "parada": leer_texto(os.path.join(d, "parada.txt")),
    }


def fmt(x, nd=0):
    if x is None or (isinstance(x, float) and math.isnan(x)):
        return "–"
    return f"{x:.{nd}f}"


def fcpu(c):
    return "–" if not c else f"{c['max']:.0f} % ({c['media']:.0f} % medio)"


def fnucleo(p):
    n, s = p["nucleo"], p["softirq"]
    return "–" if not n else f"{n['max']:.0f} % ({s['max']:.0f} %)"


def param(d, nombre, defecto=None):
    try:
        txt = open(os.path.join(d, "parametros.txt")).read()
    except OSError:
        return defecto
    m = re.findall(r"-J%s=(\S+)" % nombre, txt)
    return m[-1] if m else defecto


def contraste(p, n_tuneles, fallas, entorno):
    t = p["delta"].get("tunnels_total")
    if t is None:
        entorno.append("contraste sin tunnels_total antes y después")
    elif t != n_tuneles:
        fallas.append(f"contraste: JMeter {n_tuneles} túneles, proxy tunnels_total {t}")


def cierre(p, fallas, entorno):
    """Drenaje y parada del proxy (R-63). Sin conns_current 0 explícito no se sabe si el proxy dejó
    conexiones colgadas: la corrida no concluye. Corridas anteriores a R-63 no tienen parada.txt."""
    actual = p["drenado"].get("conns_current")
    if actual is not None and actual != 0:
        fallas.append(f"quedaron {actual} conexiones")
    elif actual is None or p["drenado_fallido"]:
        entorno.append("drenaje sin confirmar: "
                       + (p["drenado_fallido"] or "sin conns_current en metrics-drenado.txt"))
    if p["salida"] is None:
        entorno.append("sin el código de salida de socks5d")
    elif p["salida"] != 0:
        fallas.append(f"socks5d salió con {p['salida']}")
    if p["parada"] is not None and p["parada"] != "primera señal":
        fallas.append(f"parada: {p['parada']}")
    if p["capturas_fallidas"]:
        entorno.append("métricas sin confirmar: " + "; ".join(p["capturas_fallidas"]))


def eco_label(c):
    for k in ("eco", "eco con carga"):
        if k in c["labels"]:
            return c["labels"][k]
    return None


def destino(modo, fallas, entorno):
    """Un problema de la línea base no es del proxy: deja el escalón sin concluir."""
    return entorno if modo == "directo" else fallas


def medicion(d):
    """Evalúa un escalón. Devuelve (estado, motivos, datos)."""
    nombre = os.path.basename(d.rstrip("/"))
    esc = nombre.split("-")[0]
    dd, dp = os.path.join(d, "directo"), os.path.join(d, "proxy")
    cd = corrida(dd) if os.path.isdir(dd) else None
    cp = corrida(dp) if os.path.isdir(dp) else None
    p = proxy_extra(dp) if cp else None
    fallas, entorno = [], []
    datos = {"nombre": nombre, "directo": cd, "proxy": cp, "px": p}
    if cp is None:
        return FALLA, ["sin corrida por el proxy"], datos
    for modo, c in (("directo", cd), ("proxy", cp)):
        if esc == "esc7":
            break           # sus corridas están en proxy/largos y proxy/cortos
        if c and c["jmeter_salida"] not in (0, None):
            destino(modo, fallas, entorno).append(f"JMeter ({modo}) salió con {c['jmeter_salida']}")
        if c and not c["labels"]:
            fallas.append(f"sin muestras ({modo})")

    if esc == "esc1":
        ed, ep = eco_label(cd), eco_label(cp)
        if not ed or not ep:
            fallas.append("faltan muestras de eco")
        else:
            for modo, e in (("directo", ed), ("proxy", ep)):
                if e["todas"]["err"]:
                    destino(modo, fallas, entorno).append(f"{e['todas']['err']} errores ({modo})")
            lim = ed["abiertos"]["p99"] + UMBRAL_MS
            if not ep["abiertos"]["p99"] <= lim:
                fallas.append(f"p99 {ep['abiertos']['p99']} ms > {lim} ms")
            contraste(p, ep["establecimiento"]["n"], fallas, entorno)
    elif esc == "esc2":
        lab = "tunel: handshake + eco + cierre"
        ed, ep = cd["labels"].get(lab) if cd else None, cp["labels"].get(lab)
        if not ed or not ep:
            fallas.append("faltan muestras")
        else:
            rate = float(param(dp, "rate", "0"))
            for modo, e in (("directo", ed), ("proxy", ep)):
                lista = destino(modo, fallas, entorno)
                if e["todas"]["err"]:
                    lista.append(f"{e['todas']['err']} errores ({modo})")
                lograda = e["todas"]["n"] / e["ventana_s"]
                e["tasa"] = lograda
                if lograda < TASA_MIN * rate:
                    lista.append(f"tasa {lograda:.0f}/s < {TASA_MIN:.0%} de {rate:.0f}/s ({modo})")
                    # Si la línea base tampoco llega, el tope es del generador: el proxy se
                    # compara contra lo que logró la línea base.
                    if modo == "proxy" and ed["tasa"] < TASA_MIN * rate:
                        lista.pop()
                        if lograda < TASA_MIN * ed["tasa"]:
                            lista.append(f"tasa {lograda:.0f}/s < {TASA_MIN:.0%} de la línea base "
                                         f"({ed['tasa']:.0f}/s)")
            ref = referencia_esc2(d)
            if ref is not None:
                datos["ref_p99"] = ref
                if not ep["todas"]["p99"] <= ref + UMBRAL_MS:
                    fallas.append(f"p99 {ep['todas']['p99']} ms > primer escalón {ref} + {UMBRAL_MS} ms")
            ok_n = ep["todas"]["n"] - ep["todas"]["err"]
            contraste(p, ok_n, fallas, entorno)
    elif esc == "esc3":
        for modo, c in (("directo", cd), ("proxy", cp)):
            e = c["labels"].get("descarga") if c else None
            if not e:
                fallas.append(f"sin descargas ({modo})")
            elif e["todas"]["err"]:
                destino(modo, fallas, entorno).append(f"{e['todas']['err']} errores ({modo})")
    elif esc == "esc4":
        e = cp["labels"].get("eco con carga")
        if not e:
            fallas.append("sin ecos")
        elif e["todas"]["err"]:
            fallas.append(f"{e['todas']['err']} errores en los ecos")
        if nombre == "esc4-con-descargas":
            sin = os.path.join(os.path.dirname(d.rstrip("/")), "esc4-sin-descargas", "proxy")
            if os.path.isdir(sin) and e:
                es = corrida(sin)["labels"].get("eco con carga")
                if es:
                    datos["ref_p99"] = es["abiertos"]["p99"]
                    lim = es["abiertos"]["p99"] + UMBRAL_MS
                    if not e["abiertos"]["p99"] <= lim:
                        fallas.append(f"p99 con descargas {e['abiertos']['p99']} ms > {lim} ms")
    elif esc == "esc7":
        tuneles = 0
        for sub in ("largos", "cortos"):
            c = corrida(os.path.join(dp, sub))
            datos[sub] = c
            if c["jmeter_salida"] not in (0, None):
                fallas.append(f"JMeter ({sub}) salió con {c['jmeter_salida']}")
            for e in c["labels"].values():
                if e["todas"]["err"]:
                    fallas.append(f"{e['todas']['err']} errores ({sub})")
                tuneles += (e["establecimiento"]["n"] if sub == "largos"
                            else e["todas"]["n"] - e["todas"]["err"])
            if not c["labels"]:
                fallas.append(f"sin muestras ({sub})")
        t = p["delta"].get("tunnels_total")
        if t is None:
            entorno.append("contraste sin tunnels_total antes y después")
        elif t != tuneles:
            fallas.append(f"contraste: JMeter {tuneles} túneles, proxy tunnels_total {t}")
        if p["fds_antes"] != p["fds_drenado"]:
            fallas.append(f"descriptores: {p['fds_antes']} antes, {p['fds_drenado']} al final")
        rss = p["rss"]
        if len(rss) >= 20:
            dec = len(rss) // 10
            crec = statistics.median(rss[-dec:]) - statistics.median(rss[dec:2 * dec])
            datos["rss_crecimiento_kib"] = crec
            if crec > RSS_MAX_KIB:
                fallas.append(f"VmRSS creció {crec / 1024:.1f} MiB en régimen")
        else:
            fallas.append("pocas muestras de VmRSS")
    cierre(p, fallas, entorno)
    if fallas:
        return FALLA, fallas + entorno, datos
    return (NO_CONCLUYE, entorno, datos) if entorno else (OK, [], datos)


def referencia_esc2(d):
    base = os.path.dirname(d.rstrip("/"))
    pasos = sorted((int(n.split("-")[1]), n) for n in os.listdir(base)
                   if re.fullmatch(r"esc2-\d+", n))
    if not pasos:
        return None
    c = corrida(os.path.join(base, pasos[0][1], "proxy"))
    e = c["labels"].get("tunel: handshake + eco + cierre")
    return e["todas"]["p99"] if e else None


def orden(nombre):
    m = re.match(r"esc(\d+)-?(\d*)", nombre)
    return (int(m.group(1)), int(m.group(2) or 0), nombre) if m else (99, 0, nombre)


def resumen(out):
    dirs = sorted((n for n in os.listdir(out) if n.startswith("esc")
                   and os.path.isdir(os.path.join(out, n))), key=orden)
    res = [medicion(os.path.join(out, n)) for n in dirs]
    lineas = ["# Resultados de JMeter", ""]
    if os.path.exists(os.path.join(out, "lote.txt")):
        lineas += ["```text", open(os.path.join(out, "lote.txt")).read().rstrip(), "```", ""]
    lineas += ["Latencias en ms. CPU: pico de un intervalo de 5 s (100 % = un core) y media. "
               "Criterios en el encabezado de `test/stress/resumen-jmeter.py`.", ""]
    grupos = {}
    for estado, motivos, d in res:
        grupos.setdefault(d["nombre"].split("-")[0], []).append((estado, motivos, d))
    for esc in sorted(grupos, key=lambda e: int(e[3:])):
        lineas += SECCION[esc](grupos[esc]) + [""]
    estados = {e for e, _, _ in res}
    total = FALLA if FALLA in estados else NO_CONCLUYE if NO_CONCLUYE in estados else OK
    lineas.append(f"**RESULTADO: {total}**")
    texto = "\n".join(lineas) + "\n"
    with open(os.path.join(out, "resumen.md"), "w", encoding="utf-8") as f:
        f.write(texto)
    print(texto)
    return 0 if total == OK else 1


def veredicto(estado, motivos):
    return estado if estado == OK else f"{estado}: " + "; ".join(motivos)


def sec1(items):
    l = ["## Escenario 1: túneles simultáneos (eco cada 5 s)", "",
         "| Túneles | Ecos | p50 / p99 directo | p50 / p95 / p99 proxy | Establecimiento p99 directo / proxy "
         "| CPU proxy | CPU generador | Veredicto |",
         "|---:|---:|---|---|---|---|---|---|"]
    for estado, motivos, d in items:
        ed, ep = eco_label(d["directo"] or {"labels": {}}), eco_label(d["proxy"])
        if not ep:
            l.append(f"| {d['nombre']} | | | | | | | {veredicto(estado, motivos)} |")
            continue
        a, b = ep["abiertos"], ed["abiertos"] if ed else None
        l.append(f"| {d['nombre'].split('-')[1]} | {a['n']} | "
                 f"{fmt(b and b['p50'])} / {fmt(b and b['p99'])} | {a['p50']} / {a['p95']} / {a['p99']} | "
                 f"{fmt(ed and ed['establecimiento']['p99'])} / {ep['establecimiento']['p99']} | "
                 f"{fcpu(d['px']['cpu'])} | {fcpu(d['proxy']['gen'])} | {veredicto(estado, motivos)} |")
    return l


def sec2(items):
    l = ["## Escenario 2: túneles nuevos por segundo (handshake + eco + cierre)", "",
         "| Pedida | Lograda directo / proxy | p50 / p99 directo | p50 / p95 / p99 proxy | CPU proxy "
         "| CPU generador | Veredicto |", "|---:|---|---|---|---|---|---|"]
    lab = "tunel: handshake + eco + cierre"
    for estado, motivos, d in items:
        ed = d["directo"]["labels"].get(lab) if d["directo"] else None
        ep = d["proxy"]["labels"].get(lab)
        if not ep:
            l.append(f"| {d['nombre']} | | | | | | {veredicto(estado, motivos)} |")
            continue
        a = ep["todas"]
        l.append(f"| {d['nombre'].split('-')[1]}/s | {fmt(ed and ed.get('tasa'))} / {fmt(ep.get('tasa'))} | "
                 f"{fmt(ed and ed['todas']['p50'])} / {fmt(ed and ed['todas']['p99'])} | "
                 f"{a['p50']} / {a['p95']} / {a['p99']} | {fcpu(d['px']['cpu'])} | "
                 f"{fcpu(d['proxy']['gen'])} | {veredicto(estado, motivos)} |")
    return l


def sec3(items):
    l = ["## Escenario 3: throughput de descargas (100 MiB hasta 50; 50, 20 y 10 MiB después)", "",
         "| Descargas | Total directo (MiB/s) | Total proxy (MiB/s) | Proxy / directo | Por túnel proxy "
         "mín / mediana / máx | bytes_o2c del proxy (MiB/s) | CPU proxy | Núcleo del proxy (softirq) "
         "| CPU origen | CPU generador | Veredicto |", "|---:|---:|---:|---:|---|---:|---|---|---|---|---|"]
    for estado, motivos, d in items:
        ed = d["directo"]["labels"].get("descarga") if d["directo"] else None
        ep = d["proxy"]["labels"].get("descarga")
        td = ed["bytes"] / ed["ventana_s"] / 2**20 if ed else None
        tp = ep["bytes"] / ep["ventana_s"] / 2**20 if ep else None
        o2c = (d["px"]["delta"].get("bytes_o2c", 0) / ep["ventana_s"] / 2**20) if ep else None
        pt = ep and ep.get("por_tunel_mib_s")
        l.append(f"| {d['nombre'].split('-')[1]} | {fmt(td)} | {fmt(tp)} | "
                 f"{fmt(tp / td if td and tp else None, 2)} | "
                 f"{fmt(pt and pt['min'], 1)} / {fmt(pt and pt['mediana'], 1)} / {fmt(pt and pt['max'], 1)} | "
                 f"{fmt(o2c)} | {fcpu(d['px']['cpu'])} | {fnucleo(d['px'])} | {fcpu(d['px']['origen'])} | "
                 f"{fcpu(d['proxy']['gen'])} | {veredicto(estado, motivos)} |")
    return l


def sec4(items):
    l = ["## Escenario 4: justicia (20 túneles con eco cada 1 s)", "",
         "| Corrida | Ecos | p50 / p95 / p99 | Descargas completas | CPU proxy | Veredicto |",
         "|---|---:|---|---:|---|---|"]
    for estado, motivos, d in items:
        for modo in ("directo", "proxy"):
            c = d[modo]
            if not c:
                continue
            e = c["labels"].get("eco con carga")
            bg = c["labels"].get("descarga de fondo")
            if not e:
                continue
            a = e["abiertos"]
            l.append(f"| {d['nombre'][5:]} ({modo}) | {a['n']} | {a['p50']} / {a['p95']} / {a['p99']} | "
                     f"{bg['todas']['n'] - bg['todas']['err'] if bg else 0} | "
                     f"{fcpu(d['px']['cpu']) if modo == 'proxy' else '–'} | "
                     f"{veredicto(estado, motivos) if modo == 'proxy' else ''} |")
    return l


def sec7(items):
    l = ["## Escenario 7: fugas (500 túneles largos + 50 túneles cortos por segundo)", ""]
    for estado, motivos, d in items:
        p = d["px"]
        for sub in ("largos", "cortos"):
            for lab, e in d.get(sub, {"labels": {}})["labels"].items():
                t = e["abiertos"] if sub == "largos" else e["todas"]
                l.append(f"- {sub} ({lab}): {t['n']} muestras, {t['err']} errores, p50 {t['p50']} ms, "
                         f"p99 {t['p99']} ms")
        l.append(f"- Túneles por el proxy: {p['delta'].get('tunnels_total', '–')}")
        l.append(f"- Descriptores: {p['fds_antes']} antes, {p['fds_drenado']} al final")
        rss = p["rss"]
        l.append(f"- VmRSS (KiB): {p['rss_antes']} antes, máx {max(rss) if rss else '–'}, "
                 f"{p['rss_drenado']} al final; crecimiento en régimen "
                 f"{fmt(d.get('rss_crecimiento_kib'))} KiB")
        l.append(f"- CPU proxy: {fcpu(p['cpu'])}")
        l.append(f"- Veredicto: {veredicto(estado, motivos)}")
    return l


SECCION = {"esc1": sec1, "esc2": sec2, "esc3": sec3, "esc4": sec4, "esc7": sec7}


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--medicion":
        estado, motivos, _ = medicion(sys.argv[2])
        print(veredicto(estado, motivos))
        return 0 if estado == OK else 1
    if len(sys.argv) == 2:
        return resumen(sys.argv[1])
    print(__doc__.strip(), file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
