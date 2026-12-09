#!/usr/bin/env python3
"""
socks_check.py - pruebas de SOCKSv5 de punta a punta contra bin/socks5d.

Lo lanza test/integration/socks_test.sh, que decide si corre aislado (unshare) con un DNS
controlado. Solo usa la biblioteca estándar de Python 3.

Partes:
  funcional  casos de protocolo, cada uno con su verificación en access.log y en las métricas
             de la administración (contratos.md §8);
  carga      N clientes simultáneos (500 por defecto): saludo, autenticación, CONNECT por nombre
             y un eco; una barrera los retiene hasta que la administración informa N túneles
             abiertos y los N ecos llegaron (R-41); al final cuadran los BND con las conexiones
             que aceptó el eco (R-42), los pares CONNECT/CLOSE por id, los bytes por sentido, las
             métricas y los descriptores del proxy contra la línea base.

Toda lectura es de largo exacto: un saludo, una autenticación, una respuesta o un eco partidos en
varios segmentos se leen igual (R-39).

Salida: una línea por caso ("OK", "FALLA" u "OMITIDA" con el motivo) y un resumen. Código 0 si no
falló nada; 1 si algo falló; 2 si no se pudo empezar.
"""

import argparse
import asyncio
import errno
import http.server
import json
import os
import resource
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

USER, PASS = "juan", "clave"
ADMIN_USER, ADMIN_PASS = "admin", "s3cr3t"
REPLY_TIMEOUT = 30          # segundos, por lectura; solo detecta un cuelgue

# ---- DNS controlado -------------------------------------------------------------------

# nombre -> (registros A, registros AAAA). Un nombre que no está: NXDOMAIN.
DNS_ZONE = {
    "eco.test": (["127.0.0.1"], []),
    "web.test": (["127.0.0.1"], []),
    "seis.test": ([], ["::1"]),
}


def dns_server(ready_path):
    """DNS mínimo en 127.0.0.1:53 (dentro del espacio de red aislado)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 53))
    with open(ready_path, "w") as f:
        f.write("listo\n")
    while True:
        q, peer = s.recvfrom(512)
        tid = struct.unpack(">H", q[:2])[0]
        i, labels = 12, []
        while q[i]:
            labels.append(q[i + 1:i + 1 + q[i]].decode())
            i += 1 + q[i]
        name = ".".join(labels).lower()
        qtype = struct.unpack(">H", q[i + 1:i + 3])[0]
        question = q[12:i + 5]
        rcode, answers = 0, []
        if name not in DNS_ZONE:
            rcode = 3                                        # NXDOMAIN
        else:
            a4, a6 = DNS_ZONE[name]
            if qtype == 1:
                answers = [struct.pack(">HHIH", 1, 1, 60, 4) + socket.inet_pton(socket.AF_INET, ip)
                           for ip in a4]
            elif qtype == 28:
                answers = [struct.pack(">HHIH", 28, 1, 60, 16) + socket.inet_pton(socket.AF_INET6, ip)
                           for ip in a6]
        body = b"".join(b"\xc0\x0c" + a for a in answers)
        s.sendto(struct.pack(">HHHHHH", tid, 0x8180 | rcode, 1, len(answers), 0, 0)
                 + question + body, peer)


# ---- Orígenes -------------------------------------------------------------------------

def addr_str(host, port):
    """Como addr.c: "ip:puerto" o "[ip]:puerto" (columna 7 del registro)."""
    return ("[%s]:%d" if ":" in host else "%s:%d") % (host, port)


class EchoServer:
    """Eco por hilos; anota, en orden, el extremo de cada conexión que aceptó: con el proxy en el
    medio, es la dirección local del socket del proxy hacia el origen, es decir, el BND (R-42)."""

    def __init__(self, family, host):
        self.sock = socket.socket(family, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind((host, 0))
        self.sock.listen(1024)
        self.port = self.sock.getsockname()[1]
        self.host = host
        self.accepted = 0
        self.peers = []
        self.lock = threading.Lock()
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            try:
                c, peer = self.sock.accept()
            except OSError:
                return
            with self.lock:
                self.accepted += 1
                self.peers.append(addr_str(peer[0], peer[1]))
            threading.Thread(target=self._serve, args=(c,), daemon=True).start()

    def peers_since(self, k):
        with self.lock:
            return self.peers[k:]

    def dest(self):
        """Lo que el registro tiene que mostrar en la columna 7 para un túnel a este eco."""
        return addr_str(self.host, self.port)

    def _serve(self, c):
        try:
            while True:
                d = c.recv(65536)
                if not d:
                    break
                c.sendall(d)
        except OSError:
            pass
        finally:
            c.close()


class EofServer:
    """Lee hasta EOF y recién entonces responde cuántos bytes recibió y cierra: para que el
    cliente reciba algo, el cierre de su lado tiene que haber llegado como FIN (cierre parcial)
    y el otro sentido tiene que seguir abierto."""

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(16)
        self.port = self.sock.getsockname()[1]
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            try:
                c, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self._serve, args=(c,), daemon=True).start()

    def _serve(self, c):
        n = 0
        try:
            while True:
                d = c.recv(65536)
                if not d:
                    break
                n += len(d)
            c.sendall(b"recibido:%d" % n)
        except OSError:
            pass
        finally:
            c.close()


def ipv6_loopback():
    """(True, None) si se puede escuchar en [::1]; si no, (False, motivo) solo cuando falta IPv6
    (EAFNOSUPPORT al crear el socket o EADDRNOTAVAIL al enlazar). Otro error se propaga."""
    try:
        s = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)
    except OSError as e:
        if e.errno == errno.EAFNOSUPPORT:
            return False, "socket(AF_INET6): " + os.strerror(e.errno)
        raise
    try:
        s.bind(("::1", 0))
    except OSError as e:
        if e.errno == errno.EADDRNOTAVAIL:
            return False, "bind(::1): " + os.strerror(e.errno)
        raise
    finally:
        s.close()
    return True, None


# ---- Proxy y administración -----------------------------------------------------------

class Proxy:
    def __init__(self, server, client, workdir, wrapper, start_timeout=60):
        self.client = client
        self.workdir = workdir
        self.port = free_port()
        self.mport = free_port()
        env = dict(os.environ, SOCKS5_ADMIN_USER=ADMIN_USER, SOCKS5_ADMIN_PASS=ADMIN_PASS)
        self.env = env
        cmd = wrapper + [server, "-l", "127.0.0.1", "-p", str(self.port),
                         "-L", "127.0.0.1", "-P", str(self.mport), "-u", "%s:%s" % (USER, PASS)]
        self.stderr = open(os.path.join(workdir, "socks5d.err"), "w")
        self.proc = subprocess.Popen(cmd, cwd=workdir, env=env, stdout=self.stderr,
                                     stderr=subprocess.STDOUT)
        try:
            # Arrancó cuando acepta conexiones SOCKS y la administración responde METRICS de
            # verdad (bin/client con código 0 y métricas), todo dentro del plazo (R-49, R-50): el
            # reloj se vuelve a mirar después de validar la respuesta.
            deadline = time.monotonic() + start_timeout
            last = "sin intentos"
            while True:
                left = deadline - time.monotonic()
                if left <= 0:
                    raise RuntimeError("socks5d no arrancó en %d s (último error: %s)"
                                       % (start_timeout, last))
                if self.proc.poll() is not None:
                    raise RuntimeError("socks5d terminó al arrancar (ver socks5d.err)")
                try:
                    socket.create_connection(("127.0.0.1", self.port), min(1, left)).close()
                    self.metrics(timeout=deadline - time.monotonic())
                    if time.monotonic() > deadline:          # RuntimeError: no se reintenta
                        raise RuntimeError("socks5d respondió METRICS fuera del plazo de %d s"
                                           % start_timeout)
                    return
                except (OSError, ValueError, subprocess.TimeoutExpired) as e:
                    last = "%s: %s" % (type(e).__name__, e)
                    time.sleep(0.1)
        except BaseException:
            # Quien llama no recibe el objeto: si no se termina acá, el proceso queda vivo (R-44).
            self.stop()
            raise

    def admin(self, *args, timeout=60, check=False):
        """Corre `bin/client <subcomando> [operandos]` (decisión 8); la sesión termina antes de
        retornar. Con `timeout` vencido, subprocess.TimeoutExpired (el cliente se termina). Con
        `check`, OSError si bin/client no terminó con código 0 (1: el servidor rechazó el
        subcomando; 3: sin sesión o sin resultado confirmado)."""
        r = subprocess.run([self.client, "-P", str(self.mport)] + list(args),
                           stdin=subprocess.DEVNULL, capture_output=True, text=True, env=self.env,
                           timeout=max(0.01, timeout))
        if check and r.returncode != 0:
            raise OSError("bin/client %s salió con código %d: %s"
                          % (" ".join(args), r.returncode, r.stderr.strip()))
        return r.stdout

    def config(self, timeout=60):
        """`client config` como diccionario de textos; OSError si no terminó con código 0."""
        out = self.admin("config", timeout=timeout, check=True)
        return dict(line.split(" ", 1) for line in out.splitlines() if " " in line)

    def metrics(self, timeout=60):
        """`client metrics` como diccionario; OSError si bin/client no terminó con código 0 o
        si la administración no respondió con métricas (R-50)."""
        out = self.admin("metrics", timeout=timeout, check=True)
        m = {}
        for line in out.splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[1].isdigit():
                m[parts[0]] = int(parts[1])
        if "conns_total" not in m:
            raise OSError("METRICS no respondió: %r" % out)
        return m

    def fds(self):
        return len(os.listdir("/proc/%d/fd" % self.proc.pid))

    def log_lines(self):
        """access.log ya volcado: el proxy vuelca en cada vuelta del selector."""
        path = os.path.join(self.workdir, "access.log")
        if not os.path.exists(path):
            return []
        with open(path) as f:
            return [l.rstrip("\n").split("\t") for l in f if l.strip()]

    def stop(self):
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGTERM)
            try:
                self.proc.wait(timeout=120)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        if not self.stderr.closed:
            self.stderr.close()
        return self.proc.returncode


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


# ---- Cliente SOCKS (bloqueante, para los casos funcionales) -----------------------------

class Closed(Exception):
    pass


def recv_exact(s, n):
    b = b""
    while len(b) < n:
        d = s.recv(n - len(b))
        if not d:
            raise Closed("EOF después de %d de %d bytes" % (len(b), n))
        b += d
    return b


def recv_until_eof(s):
    b = b""
    while True:
        d = s.recv(65536)
        if not d:
            return b
        b += d


def eof_orderly(s):
    """True si el otro extremo cerró con FIN (recv 0), False si con RST."""
    try:
        return s.recv(1) == b""
    except ConnectionResetError:
        return False


def addr_field(host, as_name=False):
    """ATYP y DST.ADDR para un host: IPv4, IPv6 o nombre. Con `as_name`, siempre nombre (ATYP 3),
    aunque sea una IP escrita como texto: igual pasa por el resolver del proxy."""
    for fam, atyp in ((socket.AF_INET, 1), (socket.AF_INET6, 4)):
        try:
            if not as_name:
                return bytes([atyp]) + socket.inet_pton(fam, host)
        except OSError:
            pass
    raw = host.encode()
    return bytes([3, len(raw)]) + raw


def request(host, port, cmd=1, as_name=False):
    return bytes([5, cmd, 0]) + addr_field(host, as_name) + struct.pack(">H", port)


def auth_msg(user=USER, password=PASS):
    return bytes([1, len(user)]) + user.encode() + bytes([len(password)]) + password.encode()


def read_reply(s):
    """VER REP RSV ATYP BND (RFC 1928 §6), de largo exacto según ATYP."""
    head = recv_exact(s, 4)
    rest = {1: 6, 4: 18}.get(head[3])
    if rest is None:
        raise ValueError("ATYP %d inesperado en la respuesta" % head[3])
    return head + recv_exact(s, rest)


def open_tunnel(proxy, host, port, chunks=None, as_name=False):
    """Saludo con 0x02, autenticación y CONNECT. Con `chunks`, cada mensaje se manda de a un
    byte con una pausa. Retorna (socket, respuesta)."""
    s = socket.create_connection(("127.0.0.1", proxy.port), timeout=REPLY_TIMEOUT)
    msgs = [b"\x05\x01\x02", auth_msg(), request(host, port, as_name=as_name)]
    if chunks:
        for m in msgs:
            for x in m:
                s.sendall(bytes([x]))
                time.sleep(0.002)
        if recv_exact(s, 2) != b"\x05\x02" or recv_exact(s, 2) != b"\x01\x00":
            raise ValueError("saludo o autenticación inesperados")
        return s, read_reply(s)
    s.sendall(msgs[0])
    if recv_exact(s, 2) != b"\x05\x02":
        raise ValueError("saludo inesperado")
    s.sendall(msgs[1])
    if recv_exact(s, 2) != b"\x01\x00":
        raise ValueError("autenticación rechazada")
    s.sendall(msgs[2])
    return s, read_reply(s)


def bnd_of(rep):
    """BND.ADDR:BND.PORT de una respuesta (ATYP 1 o 4), con el formato de addr_str."""
    if rep[3] == 1:
        host = socket.inet_ntop(socket.AF_INET, rep[4:8])
    else:
        host = socket.inet_ntop(socket.AF_INET6, rep[4:20])
    return addr_str(host, struct.unpack(">H", rep[-2:])[0])


def is_error_reply(rep, code):
    """Respuesta de error bien formada: VER 05, el código, RSV 0, ATYP 1, BND 0.0.0.0:0."""
    return rep == bytes([5, code, 0, 1]) + bytes(6)


# ---- Registro --------------------------------------------------------------------------

def events(lines, event, fqdn=None, code=None):
    out = []
    for c in lines:
        if len(c) < 8 or c[1] != event:
            continue
        if fqdn is not None and c[5] != fqdn:
            continue
        if code is not None and c[7] != code:
            continue
        out.append(c)
    return out


# ---- Casos funcionales -----------------------------------------------------------------

class Runner:
    """Cada resultado lleva el id corto de su caso entre corchetes ("FALLA    [auth] ..."): es lo
    que leen los scripts de verificación (FALLA <id>)."""

    def __init__(self):
        self.failed = 0
        self.passed = 0
        self.skipped = 0
        self.cur = "?"

    def ok(self, name, cid=None):
        self.passed += 1
        print("OK       [%s] %s" % (cid or self.cur, name), flush=True)

    def fail(self, name, why, cid=None):
        self.failed += 1
        print("FALLA    [%s] %s: %s" % (cid or self.cur, name, why), flush=True)

    def skip(self, name, why, cid):
        self.skipped += 1
        print("OMITIDA  [%s] %s: %s" % (cid, name, why), flush=True)

    def check(self, name, cond, why, cid):
        if cond:
            self.ok(name, cid)
        else:
            self.fail(name, why, cid)
        return cond

    def case(self, name, fn, cid):
        """Corre un caso; una excepción es una falla con su mensaje."""
        self.cur = cid
        try:
            fn()
        except AssertionError as e:
            self.fail(name, str(e))
        except Exception as e:                       # noqa: BLE001 - informar cualquier error
            self.fail(name, "%s: %s" % (type(e).__name__, e))


def tunnel_echo(s, payload):
    s.sendall(payload)
    return recv_exact(s, len(payload))


def wait_for(cond, timeout, step=0.05):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if cond():
            return True
        time.sleep(step)
    return cond()


def functional(r, proxy, origins, dns, v6):
    echo4, echo6, eofs, web = origins["echo4"], origins["echo6"], origins["eof"], origins["web"]

    def new_lines(before):
        return proxy.log_lines()[before:]

    def logged_after(before, cond, timeout=5):
        ok = wait_for(lambda: cond(new_lines(before)), timeout)
        return ok, new_lines(before)

    def tunnel_case(cid, name, host, echo, family_note, expect_bnd_atyp, as_name=False):
        port = echo.port

        def run():
            before = len(proxy.log_lines())
            k = len(echo.peers_since(0))
            s, rep = open_tunnel(proxy, host, port, as_name=as_name)
            assert rep[:3] == b"\x05\x00\x00", "respuesta %s" % rep.hex()
            assert rep[3] == expect_bnd_atyp, "BND con ATYP %d" % rep[3]
            payload = os.urandom(10000)
            assert tunnel_echo(s, payload) == payload, "el eco no coincide"
            # Con el eco ya respondido, el origen aceptó la conexión: su extremo es el BND.
            peers = echo.peers_since(k)
            assert len(peers) == 1, "el eco aceptó %d conexiones en este caso" % len(peers)
            assert bnd_of(rep) == peers[0], "BND %s; el eco vio la conexión desde %s" \
                % (bnd_of(rep), peers[0])
            s.shutdown(socket.SHUT_WR)
            assert eof_orderly(s), "cierre con RST"
            s.close()
            ok, lines = logged_after(before, lambda l: len(events(l, "CLOSE")) == 1)
            assert ok, "falta CLOSE en access.log"
            con, clo = events(lines, "CONNECT"), events(lines, "CLOSE")
            assert len(con) == 1 and con[0][2] == clo[0][2], "CONNECT y CLOSE no forman un par"
            want6 = "%s:%d" % (host, port) if as_name or not host[0].isdigit() and ":" not in host else "-"
            assert con[0][5] == want6, "columna 6 %s, se esperaba %s" % (con[0][5], want6)
            bad = ["%s %s" % (ev[1], ev[6]) for ev in (con[0], clo[0]) if ev[6] != echo.dest()]
            assert not bad, "columna 7: %s; se esperaba %s en los dos eventos" \
                % (", ".join(bad), echo.dest())
            assert clo[0][3] == USER, "usuario %s en el registro" % clo[0][3]
            assert clo[0][8] == str(len(payload)) and clo[0][9] == str(len(payload)), \
                "bytes %s/%s en CLOSE" % (clo[0][8], clo[0][9])
            r.ok("%s (%s; BND %s; CONNECT/CLOSE id %s, col. 7 %s)" % (
                name, family_note, peers[0], con[0][2], con[0][6]))
        r.case(name, run, cid)

    tunnel_case("ipv4", "túnel a IPv4 literal", "127.0.0.1", echo4, "BND IPv4", 1)
    if v6[0]:
        tunnel_case("ipv6", "túnel a IPv6 literal", "::1", echo6, "BND IPv6", 4)
    else:
        r.skip("túnel a IPv6 literal", "sin IPv6 (%s)" % v6[1], "ipv6")
    if dns:
        tunnel_case("fqdn", "túnel por nombre (eco.test, A)", "eco.test", echo4, "resuelto por el proxy", 1)
        if v6[0]:
            tunnel_case("fqdn6", "túnel por nombre (seis.test, solo AAAA)", "seis.test", echo6,
                        "IPv6 resuelto por el proxy", 4)
        else:
            r.skip("túnel por nombre (seis.test, solo AAAA)", "sin IPv6 (%s)" % v6[1], "fqdn6")
    else:
        r.skip("túnel por nombre (eco.test, seis.test)", "sin DNS controlado (unshare)", "fqdn")
        tunnel_case("fqdnnum", "túnel por nombre numérico (\"127.0.0.1\" con ATYP 3)", "127.0.0.1",
                    echo4, "pasa por el resolver del proxy", 1, as_name=True)

    def bad_password():
        before = len(proxy.log_lines())
        m0 = proxy.metrics()["auth_failed"]
        s = socket.create_connection(("127.0.0.1", proxy.port), timeout=REPLY_TIMEOUT)
        s.sendall(b"\x05\x01\x02")
        assert recv_exact(s, 2) == b"\x05\x02", "saludo"
        s.sendall(auth_msg(USER, "mala") + request("127.0.0.1", echo4.port))
        assert recv_exact(s, 2) == b"\x01\x01", "no respondió 01 01"
        assert eof_orderly(s), "no cerró con FIN"
        s.close()
        ok, lines = logged_after(before, lambda l: len(events(l, "AUTH_FAIL")) == 1)
        assert ok, "falta AUTH_FAIL"
        assert events(lines, "AUTH_FAIL")[0][3] == USER, "usuario del AUTH_FAIL"
        assert not events(lines, "CONNECT") and not events(lines, "REJECT"), "el pedido pegado se procesó"
        assert proxy.metrics()["auth_failed"] == m0 + 1, "auth_failed no aumentó en 1"
        r.ok("contraseña equivocada (01 01, FIN, AUTH_FAIL, auth_failed +1, pedido descartado)")
    r.case("contraseña equivocada", bad_password, "auth")

    def no_method():
        before = len(proxy.log_lines())
        s = socket.create_connection(("127.0.0.1", proxy.port), timeout=REPLY_TIMEOUT)
        s.sendall(b"\x05\x01\x00")                      # solo "sin autenticación": no se permite
        assert recv_exact(s, 2) == b"\x05\xff", "no respondió 05 FF"
        assert eof_orderly(s), "no cerró con FIN"
        s.close()
        time.sleep(0.5)
        assert not new_lines(before), "hubo eventos en access.log: %s" % new_lines(before)
        r.ok("sin método aceptable (05 FF, FIN, ningún evento)")
    r.case("sin método aceptable", no_method, "sinmetodo")

    def rejected(cid, name, host, port, cmd, code, col6):
        def run():
            before = len(proxy.log_lines())
            m0 = proxy.metrics()["replies_%02x" % code]
            s = socket.create_connection(("127.0.0.1", proxy.port), timeout=REPLY_TIMEOUT)
            s.sendall(b"\x05\x01\x02")
            assert recv_exact(s, 2) == b"\x05\x02"
            s.sendall(auth_msg())
            assert recv_exact(s, 2) == b"\x01\x00"
            s.sendall(request(host, port, cmd))
            rep = read_reply(s)
            assert is_error_reply(rep, code), "respuesta %s" % rep.hex()
            assert eof_orderly(s), "no cerró con FIN"
            s.close()
            want = "%02x" % code
            ok, lines = logged_after(before, lambda l: len(events(l, "REJECT", code=want)) == 1)
            assert ok, "falta REJECT %s (hay %s)" % (want, lines)
            rej = events(lines, "REJECT", code=want)[0]
            assert col6 is None or rej[5] == col6, "columna 6 %s" % rej[5]
            assert not events(lines, "CONNECT"), "hubo CONNECT"
            assert proxy.metrics()["replies_%02x" % code] == m0 + 1, "replies_%s no aumentó en 1" % want
            r.ok("%s (05 %s, FIN, REJECT %s)" % (name, want, want))
        r.case(name, run, cid)

    closed = free_port()
    rejected("bind", "BIND", "127.0.0.1", echo4.port, 2, 0x07, None)
    rejected("udp", "UDP ASSOCIATE", "127.0.0.1", echo4.port, 3, 0x07, None)
    rejected("cerrado", "puerto cerrado", "127.0.0.1", closed, 1, 0x05, "-")
    rejected("prohibido", "destino prohibido (la administración)", "127.0.0.1", proxy.mport, 1, 0x02, "-")
    if dns:
        rejected("nx", "nombre inexistente (nx.test)", "nx.test", echo4.port, 1, 0x04, "nx.test:%d" % echo4.port)
    else:
        r.skip("nombre inexistente (nx.test)", "sin DNS controlado (unshare)", "nx")

    def byte_by_byte():
        before = len(proxy.log_lines())
        s, rep = open_tunnel(proxy, "127.0.0.1", echo4.port, chunks=True)
        assert rep[:2] == b"\x05\x00", "respuesta %s" % rep.hex()
        payload = os.urandom(3000)
        for x in payload[:200]:
            s.sendall(bytes([x]))
        s.sendall(payload[200:])
        assert recv_exact(s, len(payload)) == payload, "el eco no coincide"
        s.shutdown(socket.SHUT_WR)
        assert eof_orderly(s), "cierre con RST"
        s.close()
        # Cada caso espera sus propios eventos: si no, caerían en la ventana del siguiente.
        ok, _ = logged_after(before, lambda l: len(events(l, "CLOSE")) == 1)
        assert ok, "falta CLOSE"
        r.ok("saludo, autenticación, pedido y datos de a un byte")
    r.case("de a un byte", byte_by_byte, "unbyte")

    def half_close():
        before = len(proxy.log_lines())
        s, rep = open_tunnel(proxy, "127.0.0.1", eofs.port)
        assert rep[:2] == b"\x05\x00", "respuesta %s" % rep.hex()
        payload = os.urandom(200000)
        s.sendall(payload)
        s.shutdown(socket.SHUT_WR)                  # FIN del cliente; el otro sentido sigue
        got = recv_until_eof(s)
        s.close()
        assert got == b"recibido:%d" % len(payload), "recibió %r" % got[:40]
        ok, lines = logged_after(before, lambda l: len(events(l, "CLOSE")) == 1)
        assert ok, "falta CLOSE"
        clo = events(lines, "CLOSE")[0]
        assert clo[8] == str(len(payload)), "bytes c2o %s" % clo[8]
        assert clo[9] == str(len(got)), "bytes o2c %s" % clo[9]
        r.ok("cierre parcial (FIN del cliente; el origen responde después y cierra)")
    r.case("cierre parcial", half_close, "parcial")

    def timeout():
        proxy.admin("set", "handshake_timeout_ms", "1000", check=True)
        try:
            s = socket.create_connection(("127.0.0.1", proxy.port), timeout=REPLY_TIMEOUT)
            s.sendall(b"\x05")                          # saludo incompleto
            t0 = time.monotonic()
            try:
                d = s.recv(1)
            except ConnectionResetError:
                d = None
            ms = int((time.monotonic() - t0) * 1000)
            s.close()
            assert d == b"", "no cerró con FIN (%r)" % d
            assert 900 <= ms <= 3000, "cerró a los %d ms" % ms
            r.ok("plazo del handshake vencido (SET a 1000 ms; cerró con FIN a los %d ms)" % ms)
        finally:
            proxy.admin("set", "handshake_timeout_ms", "10000", check=True)
    r.case("plazo vencido", timeout, "plazo")

    def curl():
        if not origins["curl"]:
            r.skip("curl --socks5-hostname", "falta curl", "curl")
            return
        host = "web.test" if dns else "127.0.0.1"
        before = len(proxy.log_lines())
        url = "http://%s:%d/archivo" % (host, web.port)
        # Sin --noproxy "", un NO_PROXY del entorno que incluya 127.0.0.1 haría que curl vaya
        # directo al origen, sin pasar por el proxy.
        env = {k: v for k, v in os.environ.items() if k.lower() not in ("no_proxy", "all_proxy")}
        p = subprocess.run(["curl", "-sS", "--max-time", "30", "--noproxy", "",
                            "--socks5-hostname", "%s:%s@127.0.0.1:%d" % (USER, PASS, proxy.port), url],
                           capture_output=True, timeout=60, env=env)
        assert p.returncode == 0, "curl salió con %d: %s" % (p.returncode, p.stderr.decode()[:200])
        assert p.stdout == origins["web_body"], "el cuerpo no coincide (%d bytes)" % len(p.stdout)
        want = "%s:%d" % (host, web.port) if dns else None   # con una IP, curl puede mandar ATYP 1
        ok, lines = logged_after(before, lambda l: len(events(l, "CLOSE", fqdn=want)) == 1)
        assert ok, "falta CONNECT/CLOSE con %s en la columna 6" % want
        r.ok("curl --socks5-hostname a %s:%d (%s; %d bytes)" % (
            host, web.port, "el nombre lo resuelve el proxy" if dns else "sin DNS controlado",
            len(p.stdout)))
    r.case("curl --socks5-hostname", curl, "curl")


# ---- Carga: N túneles simultáneos -------------------------------------------------------

async def load_client(i, proxy_port, host, port, barrier, results):
    payload = (b"%06d:" % i) * (50 + i % 50)
    reader, writer = await asyncio.open_connection("127.0.0.1", proxy_port)
    try:
        writer.write(b"\x05\x01\x02")
        await writer.drain()
        if await reader.readexactly(2) != b"\x05\x02":
            raise ValueError("saludo")
        writer.write(auth_msg())
        await writer.drain()
        if await reader.readexactly(2) != b"\x01\x00":
            raise ValueError("autenticación")
        writer.write(request(host, port, as_name=True))   # siempre por el resolver
        await writer.drain()
        head = await reader.readexactly(4)
        rep = head + await reader.readexactly({1: 6, 4: 18}[head[3]])
        if head[1] != 0:
            raise ValueError("respuesta %02x" % head[1])
        results.setdefault("bnd", []).append(bnd_of(rep))
        writer.write(payload)
        await writer.drain()
        if await reader.readexactly(len(payload)) != payload:
            raise ValueError("eco")
        results["echoed"] += 1
        await barrier.wait()                            # retenido hasta N túneles y N ecos
        writer.write_eof()
        if await reader.read() != b"":
            raise ValueError("datos después del EOF")
        results["bytes"] += len(payload)
    finally:
        writer.close()
        try:
            await writer.wait_closed()
        except OSError:
            pass


async def load(r, proxy, n, host, port, timeout):
    """La barrera se abre solo cuando, a la vez, la administración informa N túneles abiertos y
    los N clientes recibieron su eco (R-41): ningún cliente cerró todavía, así que los N túneles
    estaban abiertos y habían llevado datos al mismo tiempo. `seen` guarda los dos contadores y
    los descriptores en ese momento, antes de liberar a nadie. Si vence el plazo o falla un
    cliente, la barrera no se abre: se cancelan los clientes pendientes y se espera que terminen.
    Cada METRICS se acota al tiempo que queda, y el plazo se mira justo antes de abrir, después
    de contar los descriptores (R-48, R-50)."""
    barrier = asyncio.Event()
    results = {"echoed": 0, "bytes": 0, "bnd": []}
    tasks = [asyncio.create_task(load_client(i, proxy.port, host, port, barrier, results))
             for i in range(n)]
    loop = asyncio.get_running_loop()

    seen = {"opened": False, "tunnels_current": None, "echoed": None, "fds": None, "expired": False}
    end = time.monotonic() + timeout
    while True:
        left = end - time.monotonic()
        if left <= 0:
            seen["expired"] = True
            break
        if any(t.done() and not t.cancelled() and t.exception() for t in tasks):
            break
        # La consulta se acota al tiempo que queda: una administración lenta no estira el plazo.
        try:
            m = await loop.run_in_executor(None, lambda: proxy.metrics(timeout=left))
        except subprocess.TimeoutExpired:
            continue
        seen["tunnels_current"], seen["echoed"] = m["tunnels_current"], results["echoed"]
        if seen["tunnels_current"] == n and seen["echoed"] == n:
            seen["fds"] = proxy.fds()
            seen["opened"] = True
            break
        await asyncio.sleep(min(0.2, max(0.0, end - time.monotonic())))

    # El reloj se mira justo antes de liberar a nadie, después de toda consulta (R-48, R-50).
    if seen["opened"] and time.monotonic() >= end:
        seen["opened"], seen["expired"] = False, True
    if seen["opened"]:
        barrier.set()
        _, pending = await asyncio.wait(tasks, timeout=timeout)
    else:
        pending = [t for t in tasks if not t.done()]
    for t in pending:
        t.cancel()
    await asyncio.gather(*tasks, return_exceptions=True)
    errors = []
    for t in tasks:
        if t.cancelled():
            errors.append("cancelado: sin terminar al vencer el plazo o tras la falla de otro cliente")
        elif t.exception() is not None:
            e = t.exception()
            errors.append("%s: %s" % (type(e).__name__, e))
    return seen, results, errors


def load_case(r, proxy, n, host, echo, timeout):
    def run():
        base = proxy.metrics()
        base_fds = proxy.fds()                           # sin sesión de administración abierta
        before = len(proxy.log_lines())
        k = len(echo.peers_since(0))
        seen, results, errors = asyncio.run(load(r, proxy, n, host, echo.port, timeout))
        assert seen["opened"], "la barrera no se abrió%s: tunnels_current %s y %s ecos (se " \
            "esperaban %d y %d a la vez)" % (" en %d s" % timeout if seen["expired"] else "",
                                             seen["tunnels_current"], seen["echoed"], n, n)
        assert not errors, "%d clientes fallaron; el primero: %s" % (len(errors), errors[0])
        assert seen["tunnels_current"] == n and seen["echoed"] == n, "barrera con %s túneles y %s " \
            "ecos" % (seen["tunnels_current"], seen["echoed"])
        bnds, peers = results["bnd"], echo.peers_since(k)
        assert len(set(bnds)) == n, "%d BND distintos entre %d respuestas" % (len(set(bnds)), len(bnds))
        assert len(peers) == n and set(bnds) == set(peers), "los BND no son las %d conexiones que " \
            "aceptó el eco (%d BND sin su conexión; el eco aceptó %d)" \
            % (n, len(set(bnds) - set(peers)), len(peers))
        ok = wait_for(lambda: proxy.metrics()["conns_current"] == base["conns_current"], timeout)
        assert ok, "el proxy no volvió a %d conexiones" % base["conns_current"]
        end = proxy.metrics()
        lines = proxy.log_lines()[before:]
        con, clo = events(lines, "CONNECT"), events(lines, "CLOSE")
        assert len(con) == n and len(clo) == n, "%d CONNECT y %d CLOSE" % (len(con), len(clo))
        ids_c, ids_x = {c[2] for c in con}, {c[2] for c in clo}
        assert len(ids_c) == n and ids_c == ids_x, "los ids de CONNECT y CLOSE no forman %d pares" % n
        c2o = sum(int(c[8]) for c in clo)
        o2c = sum(int(c[9]) for c in clo)
        assert c2o == results["bytes"] and o2c == results["bytes"], \
            "bytes en CLOSE %d/%d; enviados %d" % (c2o, o2c, results["bytes"])
        d = {k: end[k] - base[k] for k in ("tunnels_total", "replies_00", "bytes_c2o", "bytes_o2c")}
        assert d["tunnels_total"] == n and d["replies_00"] == n, "métricas %s" % d
        assert d["bytes_c2o"] == results["bytes"] and d["bytes_o2c"] == results["bytes"], \
            "métricas de bytes %s; enviados %d" % (d, results["bytes"])
        assert end["tunnels_current"] == 0, "tunnels_current %d" % end["tunnels_current"]
        fds_ok = wait_for(lambda: proxy.fds() == base_fds, 10)
        assert fds_ok, "descriptores del proxy %d; línea base %d" % (proxy.fds(), base_fds)
        r.ok("%d túneles simultáneos por %s (barrera con tunnels_current = %d y %d ecos; %d BND = "
             "conexiones del eco; pico de descriptores %s, base %d; %d pares CONNECT/CLOSE; %d bytes "
             "por sentido)" % (n, host, seen["tunnels_current"], seen["echoed"], n, seen["fds"],
                               base_fds, n, results["bytes"]))
    r.case("%d clientes" % n, run, "carga")


# ---- Diagnósticos de ASan/UBSan y valgrind ---------------------------------------------

SANITIZER_MARKS = ("ERROR: AddressSanitizer", "ERROR: LeakSanitizer", "runtime error:",
                   "SUMMARY: UndefinedBehaviorSanitizer")


def check_diagnostics(r, err_path, wrapped):
    """La salida de errores de socks5d no tiene informes de sanitizers y, bajo valgrind, ni
    errores ni descriptores propios abiertos al salir."""
    text = open(err_path, errors="replace").read() if os.path.exists(err_path) else ""
    marks = [m for m in SANITIZER_MARKS if m in text]
    r.check("sin informes de ASan/UBSan/LSan en la salida de socks5d", not marks,
            "aparecen: %s" % ", ".join(marks), "sanitizers")
    if not wrapped:
        return
    summary = [l for l in text.splitlines() if "ERROR SUMMARY:" in l]
    fds = [l for l in text.splitlines() if "FILE DESCRIPTORS:" in l]
    in_use = [l for l in text.splitlines() if "in use at exit:" in l]
    # Los tres informes son obligatorios: una salida incompleta no es una corrida limpia (R-43).
    if not summary:
        r.fail("valgrind: 0 errores", "no hay ERROR SUMMARY en la salida (¿corrió bajo valgrind?)",
               "vg-errores")
    else:
        errs = int(summary[-1].split("ERROR SUMMARY:")[1].split()[0])
        r.check("valgrind: 0 errores", errs == 0, summary[-1].strip(), "vg-errores")
    if not in_use:
        r.fail("valgrind: 0 bytes en uso al salir", "no hay \"in use at exit\" en la salida",
               "vg-bytes")
    else:
        r.check("valgrind: 0 bytes en uso al salir", " 0 bytes in 0 blocks" in in_use[-1],
                in_use[-1].strip(), "vg-bytes")
    if not fds:
        r.fail("valgrind: ningún descriptor propio abierto al salir",
               "no hay FILE DESCRIPTORS en la salida (¿falta --track-fds=yes?)", "vg-fds")
    else:
        parts = fds[-1].split("FILE DESCRIPTORS:")[1].split()
        opened, std = int(parts[0]), int(parts[2].lstrip("("))
        r.check("valgrind: ningún descriptor propio abierto al salir", opened == std, fds[-1].strip(),
                "vg-fds")


# ---- Principal -------------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server", required=True)
    ap.add_argument("--client", required=True)
    ap.add_argument("--dns", action="store_true", help="hay un DNS controlado (espacio aislado)")
    ap.add_argument("--wrapper", default="", help="prefijo para socks5d (por ejemplo, valgrind)")
    ap.add_argument("--clients", type=int, default=500)
    ap.add_argument("--load-timeout", type=int, default=120)
    ap.add_argument("--start-timeout", type=int, default=60, help="segundos para que socks5d arranque")
    ap.add_argument("--only", choices=["todo", "funcional", "carga"], default="todo")
    ap.add_argument("--keep", help="copiar access.log y socks5d.err a esta carpeta")
    ap.add_argument("--dns-server", help=argparse.SUPPRESS)
    a = ap.parse_args()
    a.server, a.client = os.path.abspath(a.server), os.path.abspath(a.client)   # corre en otra carpeta

    if a.dns_server:
        dns_server(a.dns_server)
        return 0

    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    need = 4 * a.clients + 256
    if soft < need:
        resource.setrlimit(resource.RLIMIT_NOFILE, (min(need, hard), hard))

    # Los temporales se borran siempre al terminar, después de copiar lo que pide --keep (R-44).
    work = tempfile.mkdtemp(prefix="socks_test_")
    webdir = tempfile.mkdtemp(prefix="socks_web_")
    procs = []                                             # procesos auxiliares (el DNS)
    try:
        return run(a, work, webdir, procs)
    finally:
        for p in procs:
            p.kill()
            p.wait()
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(webdir, ignore_errors=True)


def run(a, work, webdir, procs):
    r = Runner()
    if a.dns:
        ready = os.path.join(work, "dns.listo")
        procs.append(subprocess.Popen([sys.executable, "-I", os.path.abspath(__file__),
                                       "--server", "-", "--client", "-", "--dns-server", ready]))
        if not wait_for(lambda: os.path.exists(ready), 10):
            print("no arrancó el DNS controlado")
            return 2

    v6 = ipv6_loopback()
    web_body = os.urandom(1 << 20)
    with open(os.path.join(webdir, "archivo"), "wb") as f:
        f.write(web_body)

    class Quiet(http.server.SimpleHTTPRequestHandler):
        def __init__(self, *args, **kw):
            super().__init__(*args, directory=webdir, **kw)

        def log_message(self, *args):
            pass

    httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Quiet)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    origins = {
        "echo4": EchoServer(socket.AF_INET, "127.0.0.1"),
        "echo6": EchoServer(socket.AF_INET6, "::1") if v6[0] else None,
        "eof": EofServer(),
        "web": type("W", (), {"port": httpd.server_address[1]})(),
        "web_body": web_body,
        "curl": subprocess.run(["sh", "-c", "command -v curl"], capture_output=True).returncode == 0,
    }

    wrapper = a.wrapper.split() if a.wrapper else []
    print("== entorno: DNS controlado %s; IPv6 %s; proxy %s%s" % (
        "sí" if a.dns else "no (sin unshare)", "sí" if v6[0] else "no (%s)" % v6[1],
        a.server, " bajo " + a.wrapper if wrapper else ""), flush=True)
    proxy = None
    try:
        proxy = Proxy(a.server, a.client, work, wrapper, a.start_timeout)
        if a.only in ("todo", "funcional"):
            print("== funcional", flush=True)
            functional(r, proxy, origins, a.dns, v6)
        if a.only in ("todo", "carga"):
            print("== carga", flush=True)
            host = "eco.test" if a.dns else "127.0.0.1"
            load_case(r, proxy, a.clients, host, origins["echo4"], a.load_timeout)
    except Exception as e:                                # noqa: BLE001
        r.fail("arranque", "%s: %s" % (type(e).__name__, e), "arranque")
    finally:
        code = proxy.stop() if proxy else None
        if proxy is not None:
            r.check("socks5d terminó limpio con SIGTERM", code == 0, "código %s" % code, "sigterm")
            check_diagnostics(r, os.path.join(work, "socks5d.err"), bool(wrapper))
        if a.keep:                                         # también si falló el arranque
            os.makedirs(a.keep, exist_ok=True)
            for name in ("access.log", "socks5d.err"):
                src = os.path.join(work, name)
                if os.path.exists(src):
                    with open(src, "rb") as fi, open(os.path.join(a.keep, name), "wb") as fo:
                        fo.write(fi.read())
        httpd.shutdown()
        httpd.server_close()
    print("\nRESUMEN ESTOICO: %d OK, %d FALLA, %d OMITIDA" % (r.passed, r.failed, r.skipped), flush=True)
    return 1 if r.failed else 0


if __name__ == "__main__":
    sys.exit(main())
