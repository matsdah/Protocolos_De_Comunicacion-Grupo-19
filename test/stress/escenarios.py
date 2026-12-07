#!/usr/bin/env python3
"""
escenarios.py - escenarios 5 (backpressure) y 6 (DNS lento) de docs/pruebas-de-carga.md.

Lo lanza test/stress/escenarios.sh, que lo corre aislado (unshare) con un DNS controlado y lento.
Solo biblioteca estándar. Usa el cliente de administración y el arranque de socks5d de
test/integration/socks_check.py, y el origen de test/stress/origen.py (en otro proceso).

Criterios: se imprimen ANTES de medir y no se ajustan después (pruebas-de-carga.md §5). Un
escenario solo puede dar OK si la carga que declara se ejerció de verdad (R-52):
  En todas las fases de ecos: 0 errores y al menos el 90 % de los ecos previstos
  (clientes x duración / período): la tasa efectiva, no solo "algún eco".
  Escenario 5: clientes que no leen (descargas sin fin) junto a clientes que hacen ecos.
    - carga efectiva: cada cliente que no lee recibió tráfico de la fuente antes de la fase de
      ecos (bytes en su cola de recepción) y lo sigue teniendo al final; ninguno de esos sockets
      ve un cierre ni un error del otro lado (POLLRDHUP, POLLHUP, POLLERR) antes, durante (cada
      1 s) ni al final de la fase (R-55); el proxy informa al menos esos túneles abiertos en cada
      muestra; muestras de VmRSS válidas (al menos la mitad de las previstas, cada 100 ms);
    - memoria del proxy (VmRSS) <= base + (conexiones x 2 buffers) + 16 MiB;
    - ecos por el proxy: p99 <= p99 de la línea base (directo al origen) + 100 ms;
    - al final, el proxy vuelve a 0 conexiones y a sus descriptores de base.
  Escenario 6: ecos a una IP; fase A sin consultas DNS, fase B con consultas lentas en vuelo que
  llenan el pool del resolver.
    - carga efectiva: en cada muestra de la fase B (cada 0,5 s), el DNS lento tiene al menos una
      consulta en vuelo y al menos la mitad de los pedidos por nombre están esperando; los
      pedidos por nombre terminan sin errores, al menos uno se completa y todos terminan dentro
      del plazo de drenaje (3 x demora + 30 s): si queda alguno pendiente, se cancela, se espera
      y el escenario falla (R-55);
    - p99 de la fase B <= p99 de la fase A + 100 ms (y lo mismo contra la línea base directa).
    Se informa (no es criterio) cuánto tarda un nombre con el pool lleno: es la limitación
    anticipada en el diseño.
  Además, socks5d tiene que terminar con código 0 al final (R-54).

Para que se mida al proxy y no al generador (R-60):
  - cada eco se mide desde el momento en que tocaba enviarlo, no desde el envío real: si el proxy se
    traba, los ecos atrasados suman esa espera. Sin esto, una traba de 1 s deja una sola muestra
    lenta por cliente y el p99 no la ve (omisión coordinada);
  - en cada fase medida el generador (este proceso) usa como mucho el 80 % de un core; si no, la
    latencia sería la suya y la fase no vale. Cada fase informa también la CPU del proxy.

Cada fase informa n, errores, p50, p95, p99 y máximo; el criterio usa el p99. Antes y después de
cada escenario se registra lo del §6 de pruebas-de-carga.md: CPU (utime + stime) y VmRSS de cada
proceso (proxy, generador, origen y DNS), descriptores del proxy, métricas de la administración,
`ss -s` y los contadores de `nstat` de la cola de accept (si las herramientas existen; si no, "no
disponible"). Alcance: la CPU es la del escenario completo, incluida su línea base directa (R-58).

Con --calentamiento S, antes de cada escenario se hacen S segundos de ecos directos y S por el proxy
que se descartan, y se espera que el proxy vuelva a 0 conexiones: calienta los procesos que se van a
medir, que son propios de esta corrida (R-58). Si el calentamiento tiene errores o el proxy no vuelve
a 0 conexiones en 30 s, ese escenario no se mide (su línea base estaría corrida) y da FALLA, con el
diagnóstico en el JSON (R-59).

Salida: los criterios, una línea por medición, "RESULTADO <escenario>: OK|FALLA" y un JSON con
todo en --out. Código 0 si todos los escenarios pedidos pasan; 1 si alguno falla; 2 si no se pudo
empezar.
"""

import argparse
import asyncio
import fcntl
import json
import os
import platform
import resource
import select
import shutil
import socket
import statistics
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "integration"))
import socks_check as sc          # noqa: E402  (Proxy, auth_msg, request)

MARGIN_MS = 100                   # criterio del grupo (pruebas-de-carga.md §5)
MEM_MARGIN = 16 * 1024 * 1024
ECHO_SIZE = 64
RATE_MIN = 0.9                    # fracción mínima de los ecos previstos en cada fase (R-52)
GEN_CPU_MAX = 80                  # % de un core que puede usar el generador en una fase (R-60)

# ---- DNS lento --------------------------------------------------------------------------


def dns_server(ready_path, delay):
    """lento.test -> A 127.0.0.1 después de `delay` s; eco.test -> A 127.0.0.1 enseguida;
    el resto, NXDOMAIN. Cada consulta en su hilo: las demoras no se encolan. Cada 100 ms escribe
    en <ready_path>.estado cuántas consultas a lento.test tiene en vuelo y cuántas respondió (R-52)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 53))
    lock = threading.Lock()
    state = {"en_vuelo": 0, "respondidas": 0}

    def write_state():
        path = ready_path + ".estado"
        while True:
            with lock:
                data = json.dumps(state)
            with open(path + ".tmp", "w") as f:
                f.write(data)
            os.replace(path + ".tmp", path)
            time.sleep(0.1)

    threading.Thread(target=write_state, daemon=True).start()
    with open(ready_path, "w") as f:
        f.write("listo\n")

    def answer(q, peer):
        tid = struct.unpack(">H", q[:2])[0]
        i, labels = 12, []
        while q[i]:
            labels.append(q[i + 1:i + 1 + q[i]].decode())
            i += 1 + q[i]
        name, qtype = ".".join(labels).lower(), struct.unpack(">H", q[i + 1:i + 3])[0]
        question, rcode, ans = q[12:i + 5], 0, b""
        if name == "lento.test":
            with lock:
                state["en_vuelo"] += 1
            time.sleep(delay)
        if name in ("lento.test", "eco.test"):
            if qtype == 1:
                ans = b"\xc0\x0c" + struct.pack(">HHIH", 1, 1, 60, 4) + socket.inet_aton("127.0.0.1")
        else:
            rcode = 3
        with lock:
            s.sendto(struct.pack(">HHHHHH", tid, 0x8180 | rcode, 1, 1 if ans else 0, 0, 0)
                     + question + ans, peer)
            if name == "lento.test":
                state["en_vuelo"] -= 1
                state["respondidas"] += 1

    while True:
        q, peer = s.recvfrom(512)
        threading.Thread(target=answer, args=(q, peer), daemon=True).start()


# ---- Medición --------------------------------------------------------------------------

def percentile(samples, q):
    """Percentil q (0..1) por rango: el valor en la posición int(q * n) de las muestras ordenadas."""
    if not samples:
        return None
    s = sorted(samples)
    return s[min(len(s) - 1, int(q * len(s)))]


def p99(samples):
    return percentile(samples, 0.99)


def summary(samples, errors, expected=None, phase=None):
    """Latencias de una fase; con `expected`, también la tasa efectiva y si llegó al RATE_MIN; con
    `phase` (lo que retorna echo_phase), la CPU del generador y del proxy en la fase (R-60)."""
    out = {"n": len(samples), "errores": errors}
    if expected:
        out["previstos"] = int(expected)
        out["tasa_ok"] = len(samples) >= RATE_MIN * expected
    if samples:
        out.update({"p50_ms": round(statistics.median(samples), 2),
                    "p95_ms": round(percentile(samples, 0.95), 2),
                    "p99_ms": round(p99(samples), 2), "max_ms": round(max(samples), 2)})
    if phase is not None:
        out["cpu_generador_pct"] = phase["cpu_generador_pct"]
        out["cpu_proxy_pct"] = phase.get("cpu_proxy_pct")
        out["generador_ok"] = phase["cpu_generador_pct"] <= GEN_CPU_MAX
    return out


def phase_summary(phase, expected):
    return summary(phase["lat"], phase["errores"], expected, phase)


# ---- Lo que pide registrar el §6 de pruebas-de-carga.md, antes y después de cada escenario -----

def cpu_seconds(pid):
    """utime + stime del proceso, en segundos (lo mismo que mide pidstat)."""
    with open("/proc/%d/stat" % pid) as f:
        fields = f.read().rsplit(")", 1)[1].split()
    return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")


def tool_output(cmd):
    """Salida de una herramienta del sistema, o "no disponible" si no está o falla."""
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=10)
    except (OSError, subprocess.TimeoutExpired):
        return "no disponible"
    return r.stdout.strip() if r.returncode == 0 else "no disponible (código %d)" % r.returncode


def nstat_counters():
    """TcpExtListenOverflows y TcpExtListenDrops del espacio de red (nstat -az), si nstat existe."""
    out = tool_output(["nstat", "-az", "TcpExtListenOverflows", "TcpExtListenDrops"])
    if out.startswith("no disponible"):
        return out
    vals = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[0].startswith("TcpExt"):
            vals[parts[0]] = int(parts[1])
    return vals


def process_usage(pid):
    """CPU (s) y VmRSS (B) de un proceso; None si ya no existe."""
    try:
        return {"cpu_s": cpu_seconds(pid), "vmrss_B": rss_bytes(pid)}
    except (OSError, ValueError, IndexError):
        return None


def system_snapshot(proxy, pids):
    """§6: CPU y memoria de cada proceso (proxy, generador, origen, DNS), descriptores del proxy,
    métricas, sockets y cola de accept. El generador es este proceso: sus clientes son corutinas."""
    procs = {"proxy": proxy.proc.pid, "generador": os.getpid()}
    procs.update(pids)
    return {"t": time.monotonic(), "procesos": {k: process_usage(v) for k, v in procs.items()},
            "descriptores": proxy.fds(), "metricas": proxy.metrics(),
            "ss_s": tool_output(["ss", "-s"]), "nstat": nstat_counters()}


def system_record(before, after):
    wall = after["t"] - before["t"]
    cpu = {}
    for name, b in before["procesos"].items():
        a = after["procesos"].get(name)
        if b is None or a is None:
            cpu[name] = None
            continue
        used = a["cpu_s"] - b["cpu_s"]
        cpu[name] = {"cpu_s": round(used, 2), "cpu_pct": round(100 * used / wall, 1) if wall > 0 else None,
                     "vmrss_max_B": max(a["vmrss_B"], b["vmrss_B"])}
    return {"alcance": "escenario completo, incluida la línea base directa", "duracion_s": round(wall, 1),
            "cpu_por_proceso": cpu,
            "antes": {k: v for k, v in before.items() if k != "t"},
            "despues": {k: v for k, v in after.items() if k != "t"}}


async def warm_up(a, proxy, ports):
    """Ecos que se descartan (R-58): calientan el proxy, el origen y el generador de esta corrida."""
    if not a.calentamiento:
        return None
    d = await echo_phase(False, proxy.port, ports["eco"], a.ecos, a.calentamiento, a.periodo)
    v = await echo_phase(True, proxy.port, ports["eco"], a.ecos, a.calentamiento, a.periodo)
    base = await asyncio.get_running_loop().run_in_executor(None, lambda: sc.wait_for(
        lambda: proxy.metrics()["conns_current"] == 0, 30))
    warm = {"segundos_por_fase": a.calentamiento, "directo": summary(d["lat"], d["errores"]),
            "por_el_proxy": summary(v["lat"], v["errores"]), "volvio_a_0_conexiones": base}
    why = []
    if not base:
        why.append("el proxy no volvió a 0 conexiones en 30 s (conns_current %s)"
                   % proxy.metrics()["conns_current"])
    for k in ("directo", "por_el_proxy"):
        if warm[k]["errores"] or not warm[k]["n"]:
            why.append("ecos %s: %d, con %d errores" % (k, warm[k]["n"], warm[k]["errores"]))
    warm["valido"], warm["motivos"] = not why, why
    return warm


def phase_ok(s):
    """Una fase de ecos sirve como medición: 0 errores, al menos RATE_MIN de los previstos y el
    generador sin saturar (R-60)."""
    return (s["errores"] == 0 and s.get("tasa_ok", s["n"] > 0) and s["n"] > 0
            and s.get("generador_ok", True))


def queued(sock):
    """Bytes en la cola de recepción de un socket, sin leerlos (FIONREAD)."""
    return struct.unpack("i", fcntl.ioctl(sock.fileno(), termios.FIONREAD, struct.pack("i", 0)))[0]


HANGUP = select.POLLRDHUP | select.POLLHUP | select.POLLERR


def hung_up(socks):
    """Cuántos sockets ven un cierre (FIN) o un error del otro lado, sin leer nada: FIONREAD
    mide bytes pendientes, que siguen ahí después de un FIN; esto mira el estado (R-55)."""
    p = select.poll()
    for s in socks:
        p.register(s.fileno(), HANGUP)
    return sum(1 for _, ev in p.poll(0) if ev & HANGUP)


async def sample_hangups(socks, stop, period, out):
    """Cada `period` s hasta `stop`: cuántos de `socks` ven un cierre o un error."""
    while not stop.is_set():
        out.append(hung_up(socks))
        try:
            await asyncio.wait_for(stop.wait(), period)
        except asyncio.TimeoutError:
            pass


async def sample_metrics(proxy, stop, period, out):
    """Muestrea tunnels_current por la administración cada `period` s hasta `stop`."""
    loop = asyncio.get_running_loop()
    while not stop.is_set():
        try:
            m = await loop.run_in_executor(None, lambda: proxy.metrics(timeout=5))
            out.append(m["tunnels_current"])
        except (OSError, subprocess.TimeoutExpired):
            out.append(None)
        try:
            await asyncio.wait_for(stop.wait(), period)
        except asyncio.TimeoutError:
            pass


def rss_bytes(pid):
    with open("/proc/%d/status" % pid) as f:
        for line in f:
            if line.startswith("VmRSS:"):
                return int(line.split()[1]) * 1024
    return 0


class RssSampler:
    """Muestrea el VmRSS del proxy cada 100 ms en un hilo."""

    def __init__(self, pid):
        self.pid, self.max, self.samples, self._stop = pid, 0, 0, threading.Event()
        self.t = threading.Thread(target=self._run, daemon=True)

    def _run(self):
        while not self._stop.is_set():
            try:
                v = rss_bytes(self.pid)
            except OSError:
                return
            self.max = max(self.max, v)
            self.samples += 1
            time.sleep(0.1)

    def __enter__(self):
        self.t.start()
        return self

    def __exit__(self, *exc):
        self._stop.set()
        self.t.join()


async def socks_open(proxy_port, host, port, as_name):
    """Saludo, autenticación y CONNECT; retorna (reader, writer) del túnel. Si el handshake falla o
    se cancela (por ejemplo, al vencer el drenaje del escenario 6), cierra el writer antes de
    propagar: la conexión no queda abierta hasta que la recolecte el GC (R-56)."""
    reader, writer = await asyncio.open_connection("127.0.0.1", proxy_port)
    try:
        writer.write(b"\x05\x01\x02" + sc.auth_msg() + sc.request(host, port, as_name=as_name))
        await writer.drain()
        if await reader.readexactly(2) != b"\x05\x02" or await reader.readexactly(2) != b"\x01\x00":
            raise ValueError("saludo o autenticación")
        head = await reader.readexactly(4)
        await reader.readexactly({1: 6, 4: 18}[head[3]])
        if head[1] != 0:
            raise ValueError("respuesta %02x" % head[1])
    except BaseException:
        writer.close()
        raise
    return reader, writer


async def echo_client(via_proxy, proxy_port, eco_port, duration, period, out):
    """Un eco de ECHO_SIZE bytes cada `period` s durante `duration` s; anota latencias en ms."""
    try:
        if via_proxy:
            reader, writer = await socks_open(proxy_port, "127.0.0.1", eco_port, False)
        else:
            reader, writer = await asyncio.open_connection("127.0.0.1", eco_port)
    except Exception:                                   # noqa: BLE001
        out["errores"] += 1
        return
    loop = asyncio.get_running_loop()
    end = loop.time() + duration
    nxt = loop.time()
    try:
        while loop.time() < end:
            msg = os.urandom(ECHO_SIZE)
            # Desde cuándo tocaba enviarlo, no desde el envío real (omisión coordinada, R-60).
            planned = nxt
            writer.write(msg)
            await writer.drain()
            got = await asyncio.wait_for(reader.readexactly(ECHO_SIZE), timeout=30)
            if got != msg:
                out["errores"] += 1
            else:
                out["lat"].append((loop.time() - planned) * 1000)
            nxt += period
            await asyncio.sleep(max(0, nxt - loop.time()))
    except Exception:                                   # noqa: BLE001
        out["errores"] += 1
    finally:
        writer.close()


async def echo_phase(via_proxy, proxy_port, eco_port, clients, duration, period, proxy_pid=None):
    """Una fase de ecos. Registra la CPU del generador (este proceso) y, con `proxy_pid`, la del
    proxy durante la fase, en % de un core (R-60)."""
    out = {"lat": [], "errores": 0}
    t0, gen0 = time.monotonic(), cpu_seconds(os.getpid())
    prox0 = cpu_seconds(proxy_pid) if proxy_pid else None
    await asyncio.gather(*(echo_client(via_proxy, proxy_port, eco_port, duration, period, out)
                           for _ in range(clients)))
    wall = max(time.monotonic() - t0, 1e-9)
    out["cpu_generador_pct"] = round(100 * (cpu_seconds(os.getpid()) - gen0) / wall, 1)
    if proxy_pid:
        out["cpu_proxy_pct"] = round(100 * (cpu_seconds(proxy_pid) - prox0) / wall, 1)
    return out


# ---- Escenario 5 ------------------------------------------------------------------------

async def scenario5(a, proxy, ports, buf_size):
    m0 = proxy.metrics()
    base_fds = proxy.fds()
    base_rss = rss_bytes(proxy.proc.pid)
    conns = a.no_leen + a.ecos
    limit = base_rss + conns * 2 * buf_size + MEM_MARGIN
    expected = a.ecos * a.duracion / a.periodo
    rss_min = int(0.5 * a.duracion / 0.1)
    print("CRITERIO 5: VmRSS <= %d B (base %d + %d conexiones x 2 x %d B + 16 MiB), con al menos %d "
          "muestras; los %d clientes que no leen reciben tráfico antes y siguen con él al final, y el "
          "proxy informa al menos %d túneles en cada muestra de la fase; ecos con 0 errores, al menos "
          "%d%% de %d previstos por fase, medidos desde su envío previsto, con el generador en <= %d%% "
          "de un core, y p99 <= p99 directo + %d ms; al final 0 conexiones y %d descriptores"
          % (limit, base_rss, conns, buf_size, rss_min, a.no_leen, a.no_leen, int(RATE_MIN * 100),
             expected, GEN_CPU_MAX, MARGIN_MS, base_fds), flush=True)

    loop = asyncio.get_running_loop()
    pid = proxy.proc.pid
    base = await echo_phase(False, proxy.port, ports["eco"], a.ecos, a.duracion, a.periodo, pid)
    # Sockets bloqueantes que, después del pedido, nunca leen: lo que manda la fuente queda en su
    # cola de recepción (asyncio leería hasta su propio límite y lo escondería).
    stuck = []
    for _ in range(a.no_leen):
        s, rep = await loop.run_in_executor(
            None, lambda: sc.open_tunnel(proxy, "127.0.0.1", ports["fuente"]))
        if rep[1] != 0:
            raise ValueError("la fuente respondió %02x" % rep[1])
        stuck.append(s)
    await asyncio.sleep(2)                              # que se llenen los buffers
    q_before = [queued(s) for s in stuck]
    hung_before = hung_up(stuck)
    o2c_a = proxy.metrics()["bytes_o2c"]
    tunnels, hangups, stop = [], [], asyncio.Event()
    sampler = asyncio.create_task(sample_metrics(proxy, stop, 1.0, tunnels))
    watcher = asyncio.create_task(sample_hangups(stuck, stop, 1.0, hangups))
    with RssSampler(proxy.proc.pid) as rss:
        via = await echo_phase(True, proxy.port, ports["eco"], a.ecos, a.duracion, a.periodo, pid)
    stop.set()
    await sampler
    await watcher
    o2c_b = proxy.metrics()["bytes_o2c"]
    q_after = [queued(s) for s in stuck]
    hung_after = hung_up(stuck)
    for s in stuck:
        s.close()
    loop = asyncio.get_running_loop()
    back = await loop.run_in_executor(None, lambda: sc.wait_for(
        lambda: proxy.metrics()["conns_current"] == m0["conns_current"], 30))
    fds_back = await loop.run_in_executor(None, lambda: sc.wait_for(lambda: proxy.fds() == base_fds, 10))

    sb = phase_summary(base, expected)
    sv = phase_summary(via, expected)
    fed_before = sum(1 for q in q_before if q > 0)
    fed_after = sum(1 for q in q_after if q > 0)
    valid_t = [t for t in tunnels if t is not None]
    ok_open = (hung_before == 0 and hung_after == 0 and len(hangups) >= max(1, int(a.duracion / 2))
               and max(hangups) == 0)
    ok_load = (ok_open and fed_before == a.no_leen and fed_after == a.no_leen
               and len(valid_t) == len(tunnels) and len(valid_t) >= max(1, int(a.duracion / 2))
               and min(valid_t) >= a.no_leen)
    ok_rss = rss.samples >= rss_min and rss.max > 0
    ok_mem = ok_rss and rss.max <= limit
    ok_rate = phase_ok(sb) and phase_ok(sv)
    ok_p99 = ok_rate and sv["p99_ms"] <= sb["p99_ms"] + MARGIN_MS
    stuck_bytes = o2c_b - o2c_a - sv["n"] * ECHO_SIZE
    res = {
        "criterio": {"rss_max_B": limit, "margen_ms": MARGIN_MS, "muestras_rss_min": rss_min,
                     "ecos_previstos_por_fase": expected, "tasa_min": RATE_MIN},
        "rss_base_B": base_rss, "rss_max_B": rss.max, "muestras_rss": rss.samples,
        "directo": sb, "por_el_proxy": sv,
        "no_leen": {"con_trafico_antes": fed_before, "con_trafico_al_final": fed_after,
                    "cola_antes_B": q_before, "cola_al_final_B": q_after,
                    "cerrados_antes": hung_before, "cerrados_al_final": hung_after,
                    "cerrados_en_la_fase": hangups},
        "tunnels_current_en_la_fase": tunnels,
        "bytes_a_los_que_no_leen_durante_la_fase": stuck_bytes,
        "volvio_a_0_conexiones": back, "descriptores_base": base_fds, "descriptores_volvieron": fds_back,
    }
    print("  carga: %d de %d clientes que no leen con tráfico antes de la fase y %d al final (cola "
          "mínima %d B); cerrados o con error del otro lado: %d antes, máximo %s en %d muestras de la "
          "fase, %d al final; tunnels_current en la fase: mínimo %s en %d muestras -> %s" % (
              fed_before, a.no_leen, fed_after, min(q_before + q_after, default=0), hung_before,
              max(hangups, default="-"), len(hangups), hung_after,
              min(valid_t) if valid_t else "-", len(tunnels), "ok" if ok_load else "FALLA"))
    print("  memoria: base %.1f MiB, máximo %.1f MiB, límite %.1f MiB, %d muestras -> %s" % (
        base_rss / 2**20, rss.max / 2**20, limit / 2**20, rss.samples, "ok" if ok_mem else "FALLA"))
    print("  ecos directo: %s" % sb)
    print("  ecos por el proxy (con %d clientes que no leen): %s -> %s" % (
        a.no_leen, sv, "ok" if ok_p99 else "FALLA"))
    why = ("sus buffers ya estaban llenos" if ok_load
           else "sin la carga prevista: el cero no prueba que los buffers estuvieran llenos")
    print("  bytes entregados a los %d clientes que no leen durante la fase de ecos: %d (%s)"
          % (a.no_leen, stuck_bytes, why))
    print("  al final: 0 conexiones %s; descriptores de base %s" % (
        "sí" if back else "NO", "sí" if fds_back else "NO"))
    ok = ok_load and ok_mem and ok_p99 and back and fds_back
    print("RESULTADO 5: %s" % ("OK" if ok else "FALLA"), flush=True)
    return ok, res


# ---- Escenario 6 ------------------------------------------------------------------------

async def fqdn_looper(proxy_port, eco_port, stop, out):
    """Pide lento.test una y otra vez, para mantener el pool del resolver lleno. `out["en_vuelo"]`
    cuenta los pedidos que están esperando respuesta en este momento."""
    while not stop.is_set():
        t0 = time.perf_counter()
        out["en_vuelo"] += 1
        try:
            r, w = await socks_open(proxy_port, "lento.test", eco_port, True)
            out["lat"].append((time.perf_counter() - t0) * 1000)
            w.close()
        except Exception:                               # noqa: BLE001
            out["errores"] += 1
            await asyncio.sleep(0.1)
        finally:
            out["en_vuelo"] -= 1


def dns_state(path):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


async def sample_dns(path, dns, stop, out):
    """Cada 0,5 s: consultas lentas en vuelo en el DNS y pedidos por nombre esperando."""
    while not stop.is_set():
        st = dns_state(path)
        out.append({"dns_en_vuelo": st["en_vuelo"] if st else None, "pedidos_esperando": dns["en_vuelo"]})
        try:
            await asyncio.wait_for(stop.wait(), 0.5)
        except asyncio.TimeoutError:
            pass


async def scenario6(a, proxy, ports):
    expected = a.ecos * a.duracion / a.periodo
    print("CRITERIO 6: ecos con 0 errores y al menos %d%% de %d previstos en cada fase, medidos desde "
          "su envío previsto, con el generador en <= %d%% de un core; en cada muestra de la fase B, al "
          "menos una consulta lenta en vuelo en el DNS y al menos %d de %d pedidos por nombre "
          "esperando; pedidos por nombre sin errores y al menos uno completado; p99 de la fase B (con "
          "%d consultas DNS de %.1f s en vuelo) <= p99 de la fase A + %d ms, y <= p99 directo + %d ms"
          % (int(RATE_MIN * 100), expected, GEN_CPU_MAX, a.consultas // 2, a.consultas, a.consultas,
             a.demora, MARGIN_MS, MARGIN_MS), flush=True)
    pid = proxy.proc.pid
    base = await echo_phase(False, proxy.port, ports["eco"], a.ecos, a.duracion, a.periodo, pid)
    fase_a = await echo_phase(True, proxy.port, ports["eco"], a.ecos, a.duracion, a.periodo, pid)
    stop = asyncio.Event()
    dns = {"lat": [], "errores": 0, "en_vuelo": 0}
    loopers = [asyncio.create_task(fqdn_looper(proxy.port, ports["eco"], stop, dns))
               for _ in range(a.consultas)]
    await asyncio.sleep(1)                              # que el pool se llene
    samples, stop_s = [], asyncio.Event()
    sampler = asyncio.create_task(sample_dns(a.dns_estado, dns, stop_s, samples))
    fase_b = await echo_phase(True, proxy.port, ports["eco"], a.ecos, a.duracion, a.periodo, pid)
    stop_s.set()
    await sampler
    stop.set()
    # Drenaje: cada pedido en curso termina o se cancela; si quedan pendientes al vencer el
    # plazo, se cancelan, se espera su limpieza y el escenario falla (R-55).
    drain = 3 * a.demora + 30
    _, pending = await asyncio.wait(loopers, timeout=drain)
    for t in pending:
        t.cancel()
    await asyncio.gather(*loopers, return_exceptions=True)

    sb = phase_summary(base, expected)
    sa = phase_summary(fase_a, expected)
    sbb = phase_summary(fase_b, expected)
    sd = summary(dns["lat"], dns["errores"])
    in_dns = [x["dns_en_vuelo"] for x in samples]
    waiting = [x["pedidos_esperando"] for x in samples]
    ok_load = (len(samples) >= max(1, int(a.duracion)) and all(v is not None and v >= 1 for v in in_dns)
               and min(waiting, default=0) >= a.consultas // 2 and sd["errores"] == 0 and sd["n"] >= 1
               and not pending)
    ok_rate = phase_ok(sb) and phase_ok(sa) and phase_ok(sbb)
    ok_p99 = (ok_rate and sbb["p99_ms"] <= sa["p99_ms"] + MARGIN_MS
              and sbb["p99_ms"] <= sb["p99_ms"] + MARGIN_MS)
    ok = ok_load and ok_p99
    print("  carga: %d muestras en la fase B; consultas lentas en vuelo en el DNS: mínimo %s, máximo "
          "%s; pedidos por nombre esperando: mínimo %s de %d; pedidos completados %d, errores %d; "
          "pendientes al vencer el drenaje de %.0f s: %d -> %s"
          % (len(samples), min((v for v in in_dns if v is not None), default="-"),
             max((v for v in in_dns if v is not None), default="-"), min(waiting, default="-"),
             a.consultas, sd["n"], sd["errores"], drain, len(pending), "ok" if ok_load else "FALLA"))
    print("  ecos directo: %s" % sb)
    print("  fase A (sin DNS):  %s" % sa)
    print("  fase B (DNS lento): %s -> %s" % (sbb, "ok" if ok_p99 else "FALLA"))
    print("  informativo: %d pedidos por nombre completados en la fase B; tardaron p50 %s ms, "
          "máximo %s ms (con el pool lleno, un nombre espera su turno); errores %d"
          % (sd["n"], sd.get("p50_ms"), sd.get("max_ms"), sd["errores"]))
    print("RESULTADO 6: %s" % ("OK" if ok else "FALLA"), flush=True)
    return ok, {"criterio": {"margen_ms": MARGIN_MS, "ecos_previstos_por_fase": expected,
                             "tasa_min": RATE_MIN, "pedidos_esperando_min": a.consultas // 2},
                "directo": sb, "fase_a": sa, "fase_b": sbb, "pedidos_por_nombre": sd,
                "pendientes_al_drenar": len(pending), "drenaje_s": drain,
                "muestras_fase_b": samples}


# ---- Principal ---------------------------------------------------------------------------

def environment(server, root):
    info = {"kernel": platform.release(), "python": platform.python_version(),
            "cpus": os.cpu_count(), "ulimit_n": resource.getrlimit(resource.RLIMIT_NOFILE)}
    try:
        with open("/proc/cpuinfo") as f:
            info["cpu"] = next((l.split(":", 1)[1].strip() for l in f if l.startswith("model name")), "?")
    except OSError:
        pass
    try:
        info["commit"] = subprocess.run(["git", "-C", root, "rev-parse", "--short", "HEAD"],
                                        capture_output=True, text=True).stdout.strip()
    except OSError:
        pass
    # Flags con que se compiló socks5d, si el binario los guardó (DW_AT_producer, con -g).
    try:
        out = subprocess.run(["readelf", "--debug-dump=info", server], capture_output=True,
                             text=True).stdout
        prod = next((l.split(":", 1)[1].strip() for l in out.splitlines() if "DW_AT_producer" in l), "")
        info["compilacion"] = prod
    except OSError:
        info["compilacion"] = "?"
    syms = subprocess.run(["nm", server], capture_output=True, text=True).stdout
    info["asan"] = "__asan_init" in syms
    return info


def print_cpu(rec):
    parts = ["%s %s" % (k, "-" if v is None else "%.1f %%" % v["cpu_pct"]) for k, v in rec["cpu_por_proceso"].items()]
    print("  sistema (%s, %.0f s): CPU %s" % (rec["alcance"], rec["duracion_s"], ", ".join(parts)))


async def run(a, proxy, ports, buf_size, pids):
    results, ok = {}, True
    for esc in ("5", "6"):
        if a.escenario not in (esc, "todo"):
            continue
        warm = await warm_up(a, proxy, ports)
        if warm is not None:
            print("  calentamiento (%s s por fase, se descarta): directo %d ecos, por el proxy %d ecos"
                  % (a.calentamiento, warm["directo"]["n"], warm["por_el_proxy"]["n"]), flush=True)
            if not warm["valido"]:
                # Medir sobre esta base daría una referencia corrida (el escenario 5 compara el cierre
                # con las conexiones del principio): el escenario no se mide y falla (R-59).
                print("  calentamiento FALLA: %s; el escenario %s no se mide" % ("; ".join(warm["motivos"]), esc))
                print("RESULTADO %s: FALLA" % esc, flush=True)
                ok, results["escenario_" + esc] = False, {"medido": False, "calentamiento": warm}
                continue
        before = system_snapshot(proxy, pids)
        if esc == "5":
            o, r = await scenario5(a, proxy, ports, buf_size)
        else:
            o, r = await scenario6(a, proxy, ports)
        r["sistema"] = system_record(before, system_snapshot(proxy, pids))
        r["calentamiento"] = warm
        print_cpu(r["sistema"])
        ok, results["escenario_" + esc] = ok and o, r
    return ok, results


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server", required=True)
    ap.add_argument("--client", required=True)
    ap.add_argument("--escenario", choices=["5", "6", "todo"], default="todo")
    ap.add_argument("--ecos", type=int, default=50, help="clientes que hacen ecos")
    ap.add_argument("--periodo", type=float, default=0.1, help="segundos entre ecos")
    ap.add_argument("--duracion", type=float, default=30, help="segundos por fase")
    ap.add_argument("--no-leen", type=int, default=50, help="escenario 5: clientes que no leen")
    ap.add_argument("--consultas", type=int, default=64, help="escenario 6: nombres en vuelo")
    ap.add_argument("--demora", type=float, default=3.0, help="escenario 6: demora del DNS (s)")
    ap.add_argument("--calentamiento", type=float, default=0,
                    help="segundos de ecos que se descartan antes de cada escenario (R-58)")
    ap.add_argument("--out", help="carpeta para el JSON, access.log y la salida de socks5d")
    ap.add_argument("--dns-server", help=argparse.SUPPRESS)
    a = ap.parse_args()
    a.dns_estado = None
    if a.dns_server:
        dns_server(a.dns_server, a.demora)
        return 0
    a.server, a.client = os.path.abspath(a.server), os.path.abspath(a.client)
    root = os.path.abspath(os.path.join(HERE, "..", ".."))

    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    resource.setrlimit(resource.RLIMIT_NOFILE, (hard, hard))
    env = environment(a.server, root)
    print("== entorno: %s" % json.dumps(env, ensure_ascii=False), flush=True)
    if env["asan"]:
        print("socks5d está compilado con ASan: para medir, make clean && make CFLAGS=-O2")
        return 2
    if not env.get("compilacion"):
        print("aviso: socks5d no guarda sus flags (compilar con make CFLAGS=\"-O2 -g\" para que conste -O2)")
    elif "-O2" not in env["compilacion"]:
        print("socks5d no está compilado con -O2: %s" % env["compilacion"])
        return 2

    # Ningún proceso auxiliar ni temporal queda al terminar, tampoco si falla el arranque; la
    # evidencia se copia antes a --out (mismo criterio que R-44 en la prueba de integración).
    work = tempfile.mkdtemp(prefix="escenarios_")
    procs = []
    ok, results, code = False, {}, None
    try:
        ready = os.path.join(work, "dns.listo")
        a.dns_estado = ready + ".estado"
        procs.append(subprocess.Popen([sys.executable, "-I", os.path.abspath(__file__), "--server",
                                       "-", "--client", "-", "--demora", str(a.demora),
                                       "--dns-server", ready]))
        if not sc.wait_for(lambda: os.path.exists(ready), 10):
            print("no arrancó el DNS controlado")
            return 2
        origin = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "origen.py"),
                                   "--eco", "0", "--fuente", "0", "--http", "0"],
                                  stdout=subprocess.PIPE, text=True)
        procs.append(origin)
        ports = json.loads(origin.stdout.readline())
        proxy = sc.Proxy(a.server, a.client, work, [])
        try:
            # Sin un buffer_size confirmado no se mide: el escenario 5 lo usa para saber cuánto
            # puede retener el proxy por conexión.
            try:
                buf_size = int(proxy.config().get("buffer_size", "0"))
            except (OSError, ValueError, subprocess.TimeoutExpired) as e:
                print("config no respondió: %s" % e)
                buf_size = 0
            if buf_size <= 0:
                print("sin un buffer_size positivo en config: no se mide")
            else:
                ok, results = asyncio.run(run(a, proxy, ports, buf_size,
                                              {"origen": origin.pid, "dns": procs[0].pid}))
        finally:
            code = proxy.stop()
        results["entorno"] = env
        results["parametros"] = {k: v for k, v in vars(a).items() if k not in ("dns_server",)}
        results["socks5d_salida"] = code
        # El proxy tiene que terminar limpio con SIGTERM: una caída al salir es una falla (R-54).
        print("socks5d terminó con código %s -> %s" % (code, "ok" if code == 0 else "FALLA"))
        ok = ok and code == 0
    finally:
        for p in procs:
            p.kill()
            p.wait()
        if a.out:
            os.makedirs(a.out, exist_ok=True)
            if results:
                with open(os.path.join(a.out, "escenarios.json"), "w") as f:
                    json.dump(results, f, indent=2, ensure_ascii=False)
            for name in ("access.log", "socks5d.err"):
                src = os.path.join(work, name)
                if os.path.exists(src):
                    with open(src, "rb") as fi, open(os.path.join(a.out, name), "wb") as fo:
                        fo.write(fi.read())
        shutil.rmtree(work, ignore_errors=True)
    print("\nRESULTADO: %s" % ("OK" if ok else "FALLA"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
