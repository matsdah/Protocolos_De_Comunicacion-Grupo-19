#!/usr/bin/env python3
"""
origen.py - servidor de origen para las pruebas de carga. Sirve todo desde memoria, sin disco.

Tres servicios (pruebas-de-carga.md §3; test/stress/README.md):
  eco     TCP: devuelve lo que recibe (sirve para el eco por líneas de los planes de JMeter);
  fuente  TCP: apenas acepta, escribe sin parar hasta que el cliente cierra (escenario 5);
  http    HTTP/1.1: GET /<N>.bin devuelve N bytes generados en memoria (planes de descarga);
          N admite los sufijos K, M y G (KiB, MiB, GiB): /100M.bin son 100 MiB, el valor por
          defecto de download_path en throughput.jmx y justicia.jmx (R-53).

Uso:
  python3 test/stress/origen.py [--host 127.0.0.1] [--eco 7] [--fuente 9] [--http 8000]
Un puerto 0 elige uno libre; los puertos efectivos se escriben en una línea JSON al arrancar.
Solo biblioteca estándar.
"""

import argparse
import asyncio
import json
import re

CHUNK = bytes(range(256)) * 256          # 64 KiB de patrón fijo
UNITS = {"": 1, "K": 1 << 10, "M": 1 << 20, "G": 1 << 30}


class Counters:
    def __init__(self):
        self.fuente_bytes = {}           # conexión -> bytes escritos por la fuente
        self.next_id = 0


async def handle_eco(reader, writer):
    try:
        while True:
            data = await reader.read(65536)
            if not data:
                break
            writer.write(data)
            await writer.drain()
    except (ConnectionError, asyncio.IncompleteReadError):
        pass
    finally:
        writer.close()


def make_fuente(counters):
    async def handle_fuente(reader, writer):
        cid = counters.next_id
        counters.next_id += 1
        counters.fuente_bytes[cid] = 0
        try:
            while True:
                writer.write(CHUNK)
                await writer.drain()             # se bloquea cuando el cliente no lee
                counters.fuente_bytes[cid] += len(CHUNK)
        except (ConnectionError, OSError):
            pass
        finally:
            writer.close()
    return handle_fuente


async def handle_http(reader, writer):
    try:
        while True:
            head = await reader.readuntil(b"\r\n\r\n")
            line = head.split(b"\r\n", 1)[0].decode(errors="replace")
            m = re.match(r"GET /(\d+)([KMG]?)\.bin HTTP/1\.[01]$", line)
            if not m:
                writer.write(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n")
                await writer.drain()
                continue
            n = int(m.group(1)) * UNITS[m.group(2)]
            writer.write(b"HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                         b"Content-Length: %d\r\n\r\n" % n)
            while n > 0:
                part = CHUNK if n >= len(CHUNK) else CHUNK[:n]
                writer.write(part)
                await writer.drain()
                n -= len(part)
            if b"connection: close" in head.lower():
                break
    except (ConnectionError, asyncio.IncompleteReadError, asyncio.LimitOverrunError):
        pass
    finally:
        writer.close()


async def start(host, eco=0, fuente=0, http=0, counters=None):
    """Arranca los tres servicios en el loop actual. Retorna (servidores, puertos, contadores)."""
    counters = counters or Counters()
    servers = {
        "eco": await asyncio.start_server(handle_eco, host, eco, backlog=4096),
        "fuente": await asyncio.start_server(make_fuente(counters), host, fuente, backlog=4096),
        "http": await asyncio.start_server(handle_http, host, http, backlog=4096),
    }
    ports = {k: s.sockets[0].getsockname()[1] for k, s in servers.items()}
    return servers, ports, counters


async def main_async(a):
    servers, ports, _ = await start(a.host, a.eco, a.fuente, a.http)
    print(json.dumps(ports), flush=True)
    await asyncio.gather(*(s.serve_forever() for s in servers.values()))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--eco", type=int, default=7)
    ap.add_argument("--fuente", type=int, default=9)
    ap.add_argument("--http", type=int, default=8000)
    try:
        asyncio.run(main_async(ap.parse_args()))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
