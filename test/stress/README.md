# Pruebas de carga con JMeter

Planes para los escenarios de [pruebas-de-carga.md](../../docs/pruebas-de-carga.md). Ese documento
define **qué** medir y cómo evitar medir mal; este explica cómo correr los planes.

> Estado: los planes están escritos pero **todavía no se ejecutaron**. El proxy ya hace túneles; lo
> primero a verificar es la autenticación SOCKS de Java (ver abajo).

| Plan | Escenario | Qué mide |
|------|-----------|----------|
| `jmeter/concurrencia.jmx` | 1 y 7 | Túneles simultáneos con un eco cada 5 s; con `duration=3600`, fugas |
| `jmeter/tasa.jmx` | 2 | Túneles nuevos por segundo, a tasa fija |
| `jmeter/throughput.jmx` | 3 | Descargas simultáneas: throughput total y por túnel |
| `jmeter/justicia.jmx` | 4 | Latencia de ecos con descargas de fondo |

Los escenarios 5 (backpressure) y 6 (DNS lento) van con scripts, no con JMeter.

## Requisitos

- Java 17 y [JMeter 5.6.3](https://jmeter.apache.org/download_jmeter.cgi). Siempre sin interfaz (`-n`).
- En el origen:
  - un servidor de eco TCP por líneas en `origin_port`;
  - un servidor HTTP en `http_port` que sirva `download_path`.

  Para una prueba rápida del HTTP: `head -c 100M /dev/zero > 100M.bin && python3 -m http.server 8000`.
- El proxy compilado para medir: `make clean && make CFLAGS=-O2` (sin `SAN=1`).

## Entorno

`netns.sh` crea tres *network namespaces* unidos por un bridge (requiere root, `iproute2` y `tc`):

| Namespace | IPv4 | Extra | IPv6 |
|-----------|------|-------|------|
| `estoi-gen` | `10.0.0.1` | `10.0.1.1`–`10.0.1.4` | `fd00::1` |
| `estoi-proxy` | `10.0.0.2` | – | `fd00::2` |
| `estoi-origin` | `10.0.0.3` | `10.0.3.1`–`10.0.3.4` | `fd00::3` |

Las IPs extra (y varios puertos de origen) evitan agotar los puertos efímeros. Cada namespace tiene
`ip_local_port_range` 1024–65535, `tcp_tw_reuse` y `somaxconn` 4096, sin tocar los del host.

```sh
sudo env NETNS_DELAY=10ms test/stress/netns.sh up   # demora de netem al salir de cada namespace
sudo test/stress/netns.sh exec origin python3 -m http.server 8000 &
sudo test/stress/netns.sh exec proxy env SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=secreto \
    ./bin/socks5d -u juan:clave &
sudo test/stress/netns.sh exec gen jmeter -n -t ... -DsocksProxyHost=10.0.0.2 ...
sudo test/stress/netns.sh exec proxy test/stress/observe.sh "$(pgrep socks5d)" 5 > proxy.csv &
sudo test/stress/netns.sh down
```

- `exec` sube `ulimit -n` a 65536 (`NETNS_NOFILE`) y corre como root: `sudo` descarta el entorno,
  por eso las credenciales van con `env`. El proxy escribe `access.log` en el directorio actual.
- Con `NETNS_DELAY=10ms` cada tramo suma 20 ms de RTT: 40 ms de punta a punta pasando por el proxy.
- La línea base (sin proxy) es la misma corrida desde `estoi-gen` directo a `10.0.0.3`.
- `observe.sh` va en el namespace del proceso, porque `ss` y `nstat` solo ven los sockets de su
  namespace. Escribe una línea CSV por intervalo con lo del §6 de
  [pruebas-de-carga.md](../../docs/pruebas-de-carga.md): CPU del intervalo, RSS, descriptores,
  conexiones TCP establecidas y en TIME_WAIT, y desbordes de la cola de `accept`.

## Cómo correrlos

```sh
jmeter -n -t test/stress/jmeter/concurrencia.jmx -l resultados/concurrencia-500.jtl \
    -DsocksProxyHost=10.0.0.2 -DsocksProxyPort=1080 \
    -Jsocks_user=juan -Jsocks_pass=clave \
    -Jtcp.eolByte=10 \
    -Jorigin_host=10.0.0.3 -Jorigin_port=7 -Jthreads=500 -Jduration=180
```

- `-D` son propiedades de la JVM: `socksProxyHost` y `socksProxyPort` hacen que todo socket de Java
  pase por el proxy. **Línea base:** la misma corrida sin esas dos opciones.
- `-J` son propiedades de JMeter: las lee cada plan con `__P()`.
- `-Jtcp.eolByte=10` es obligatorio para los planes con eco: el TCP Sampler da por terminada la
  respuesta al recibir un `\n`. Sin eso espera hasta el timeout.
- El origen debe tener una IP propia, no `localhost`: Java no usa el proxy para destinos locales.

### Propiedades

| Propiedad | Planes | Por defecto | Significado |
|-----------|--------|-------------|-------------|
| `socks_user`, `socks_pass` | todos | vacío | Credenciales SOCKS (RFC 1929). Vacío: sin autenticación |
| `origin_host` | todos | `10.0.0.3` | IP del origen |
| `origin_port` | concurrencia, tasa, justicia | `7` | Puerto del eco |
| `http_port`, `download_path` | throughput, justicia | `8000`, `/100M.bin` | Descarga HTTP |
| `threads` | concurrencia, tasa, throughput | 100, 50, 10 | Hilos (túneles o descargas simultáneas) |
| `rampup` | todos | 30 / 10 | Segundos hasta tener todos los hilos |
| `duration` | todos | `180` | Segundos de la corrida |
| `echo_interval_ms` | concurrencia, justicia | 5000, 1000 | Pausa entre ecos de un túnel |
| `rate` | tasa | `50` | Túneles por segundo (total) |
| `bg_threads`, `echo_threads` | justicia | 100, 20 | Descargas de fondo y túneles de eco |
| `timeout_ms`, `connect_timeout_ms` | todos | 10000 | Plazos de respuesta y de conexión |

### Autenticación SOCKS de Java

Cada plan tiene un *setUp* que registra un `java.net.Authenticator` global con `socks_user` y
`socks_pass`, y además define `java.net.socks.username/password`. Antes de medir, confirmar con una
corrida corta que funciona: en `access.log` tienen que aparecer líneas `CONNECT` con el usuario.
`METRICS` no debe mostrar `auth_failed` creciendo.

## Reporte

```sh
jmeter -g resultados/concurrencia-500.jtl -o resultados/concurrencia-500/
```

Genera un reporte HTML con percentiles (p95, p99), errores y throughput por etiqueta. Los `.jtl` y los
reportes no se versionan: van al informe las curvas y sus conclusiones.

## Contrastar con las métricas del proxy (regla 6)

Tomar `METRICS` con el cliente antes y después de cada corrida:

```sh
printf 'METRICS\n' | ./bin/client -P 8080
```

| JMeter | Métrica del proxy | Debe cumplirse |
|--------|-------------------|----------------|
| Muestras de `tasa.jmx` | `tunnels_total` (diferencia) | Iguales, salvo los errores |
| Hilos activos de `concurrencia.jmx` | `tunnels_current` durante la corrida | Iguales |
| Bytes recibidos de `throughput.jmx` | `bytes_o2c` (diferencia) | Iguales, más los encabezados HTTP |
| Errores | `replies_01` … `replies_08` | Explican los errores de conexión |
| Fin de la corrida | `conns_current`, `tunnels_current` | Vuelven a 0 |

Si no cuadran, la corrida se descarta.
