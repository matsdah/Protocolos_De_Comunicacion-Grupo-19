# Pruebas de carga con JMeter

Planes para los escenarios de [pruebas-de-carga.md](../../docs/pruebas-de-carga.md). Ese documento
define **qué** medir y cómo evitar medir mal; este explica cómo correr los planes.

> Estado: los escenarios 1 a 4 y 7 se corrieron con `jmeter.sh` (abajo), que no necesita root, y los 5
> y 6 con `corridas-finales.sh`. Los resultados y las conclusiones están en
> [pruebas-de-carga.md](../../docs/pruebas-de-carga.md) §8 (JMeter) y §9 (escenarios 5 y 6). La
> autenticación SOCKS de Java funciona con el `Authenticator` del setUp: el proxy registra `CONNECT`
> con el usuario y `auth_failed` queda en 0.

| Plan | Escenario | Qué mide |
|------|-----------|----------|
| `jmeter/concurrencia.jmx` | 1 y 7 | Túneles simultáneos con un eco cada 5 s; con `duration=3600`, fugas |
| `jmeter/tasa.jmx` | 2 | Túneles nuevos por segundo, a tasa fija |
| `jmeter/throughput.jmx` | 3 | Descargas simultáneas: throughput total y por túnel |
| `jmeter/justicia.jmx` | 4 | Latencia de ecos con descargas de fondo |

Los escenarios 5 (backpressure) y 6 (DNS lento) van con scripts, no con JMeter (ver abajo).

## Requisitos

- Java 17 y [JMeter 5.6.3](https://jmeter.apache.org/download_jmeter.cgi). Siempre sin interfaz (`-n`).
- En el origen: `python3 test/stress/origen.py --host <IP del origen>` levanta, desde memoria,
  - el eco TCP en `origin_port` (7 por defecto);
  - el HTTP en `http_port` (8000): `GET /<N>.bin` devuelve N bytes; N admite los sufijos `K`, `M` y
    `G` (KiB, MiB, GiB), así el `download_path` por defecto de los planes, `/100M.bin`, son 100 MiB
    (`/104857600.bin` es lo mismo);
  - una fuente que escribe sin parar en el puerto 9 (escenario 5).

  Con `netns.sh`: `sudo test/stress/netns.sh exec origin python3 test/stress/origen.py --host 10.0.0.3 &`.
- El proxy compilado para medir: `make clean && make CFLAGS="-O2 -g"` (sin `SAN=1`). El `-g` no cambia
  el código y deja constancia de `-O2` en el binario (R-46).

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

## Corrida automática (`jmeter.sh`)

```sh
make clean && make CFLAGS="-O2 -g"
test/stress/jmeter.sh --out test/stress/resultados/jmeter-1 1 2 3 4 7   # ~3 h; sin el 7, ~2 h
```

- **Sin root.** Si no corre como root, se relanza dentro de `unshare -rn --mount` con un `/run`
  propio: ahí `netns.sh` arma sus tres namespaces, el bridge y `netem` igual que con `sudo`, y todo
  desaparece al terminar. Los pasos de abajo con `sudo` siguen sirviendo para correr a mano.
- **JMeter 5.6.3** en `~/apache-jmeter-5.6.3` o en `JMETER`. El paquete `jmeter` de Ubuntu es el 2.13
  y no sirve: no trae Groovy, que usan los setUp.
- **Cores fijos** (regla 3): proxy en el core 1, origen en el 2 y JMeter del 4 en adelante.
- Cada medición es una corrida **directa** y otra **por el proxy**, con un `socks5d` nuevo, de
  `DURACION` segundos (180). Por cada una quedan el `.jtl`, `METRICS` antes, después y al drenar,
  descriptores y `VmRSS`, `observe.sh` del proxy, del origen y de JMeter, y `nucleos.csv`: el uso
  de cada núcleo con irq y softirq, que la CPU del proceso no incluye (R-62).
- **Disco local.** Cada medición corre en un directorio temporal de WSL y se copia a `--out` al
  terminar: con el proxy escribiendo `access.log` en `/mnt/*`, el disco de Windows lo trababa ~1 s
  (R-61).
- **Escalones:** escenario 1 con 100, 250, 500, 1000, 2000 y 4000 túneles; escenario 2 con 50, 100,
  200, 400 y 800 túneles/s. Los dos cortan en el primer escalón que no aprueba. Escenario 3 con 1, 10,
  50, 100, 250 y 500 descargas: de 100 MiB hasta 50, y de 50, 20 y 10 MiB después, para que cada una
  dure ~10 s y no se mida el plazo de JMeter. Escenario 4: con 100 descargas de fondo (directo y por
  el proxy) y sin descargas (por el proxy). Escenario 7: 500 túneles largos y 50 túneles cortos por
  segundo durante una hora, para tener altas y bajas todo el tiempo.
- Al final, `resumen-jmeter.py` escribe `resumen.md` y sale con 1 si algún escalón no da OK. Un
  escalón da **NO CONCLUYE** si falla la línea base (errores, tasa o JMeter): el límite es del
  entorno y no se compara contra él (regla 2).
- **Parada del proxy (R-63).** El proxy ya no corta las conexiones a los 5 s de la señal, así que
  la parada tiene plazos propios: cada consulta `METRICS` tiene `CONSULTA_S` (5 s); el drenaje,
  `DRENAJE_S` (60 s) en total para que `METRICS` confirme `conns_current 0` (el plazo se lleva en
  centésimas con el reloj monotónico de `/proc/uptime`: cada consulta tiene como plazo lo que
  queda, y un 0 que llega después del límite no cuenta); y después de cada
  señal se esperan `PARADA_S` (30 s). Si no termina con la primera, se manda la segunda y, si
  tampoco, SIGKILL; si ni así termina en 5 s, no se lo espera: se guarda la evidencia y el lote se
  detiene. Cada corrida guarda `metrics-drenado.txt`, `parada.txt` y `socks5d-salida.txt`;
  `drenado-fallido.txt` con el motivo si no se confirmó el drenaje; y `consultas-fallidas.txt` si
  falló la captura de las métricas de antes o de después. Las señales van al PID de esa corrida:
  el lanzador hace `exec` hasta `socks5d`.
- En todos los escenarios: si quedaron conexiones, si `socks5d` no salió con 0 o si hizo falta más
  que la primera señal, el escalón falla; si el drenaje, el código de salida o las métricas de
  antes y después no se pudieron confirmar, **NO CONCLUYE**. Los contrastes usan solo contadores
  que están en las dos capturas.

Criterios, fijados antes de medir (el detalle está en el encabezado de `resumen-jmeter.py`):

| Escenario | Aprueba si |
|-----------|------------|
| 1 | 0 errores y p99 de los ecos por el proxy ≤ p99 directo + 100 ms |
| 2 | 0 errores, al menos el 95 % de la tasa pedida y p99 ≤ p99 del primer escalón por el proxy + 100 ms |
| 3 | 0 errores (el throughput se informa) |
| 4 | 0 errores en los ecos y p99 con descargas ≤ p99 sin descargas + 100 ms (los dos por el proxy) |
| 7 | 0 errores, 0 conexiones al final, los descriptores vuelven al valor inicial y `VmRSS` no crece en régimen (≤ 5 MiB entre el segundo y el último décimo) |

En todos, los túneles de JMeter tienen que coincidir con `tunnels_total` del proxy (regla 6).

- **Escenario 1:** la primera muestra de cada túnel incluye el saludo, la autenticación y el CONNECT,
  y se informa aparte como "establecimiento". El túnel se identifica por el hilo de JMeter, no por la
  columna `Connect`, que a veces vale 1 ms en una conexión ya abierta. Para ver el tope del proxy
  (`max_clients`, 5056 con el límite de descriptores por defecto): `ESC1_PASOS="5000 6000"`. El
  escalón de 6000 da FALLA a propósito; lo que importa es `conns_peak` y el p99 de los admitidos.
- **Escenario 2:** se compara contra el propio proxy porque, con 20 ms de RTT por tramo, el handshake
  suma unos 100 ms por diseño: un túnel tarda ~140 ms por el proxy y ~40 ms directo. Si la línea
  base no llega a la tasa pedida, el proxy tiene que lograr el 95 % de lo que logró ella.
- **Escenario 7:** `VmRSS` al final se informa, pero no decide. glibc puede quedarse con la memoria
  liberada, así que no distingue una fuga de un caché del asignador. El crecimiento con carga
  constante sí la distingue.

## Cómo correrlos a mano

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

## Escenarios 5 y 6 (scripts)

```sh
make clean && make CFLAGS="-O2 -g"
test/stress/escenarios.sh todo --out resultados/escenarios-5-6
```

No usa `netns.sh`: corre aislado con `unshare -rn --mount`, **sin root**, en un espacio de red con
solo loopback y un DNS controlado que demora `lento.test`. Necesita `python3`. Imprime los criterios
**antes** de medir, una línea por medición, `RESULTADO 5/6: OK|FALLA`, el código con que terminó
`socks5d` (tiene que ser 0) y `RESULTADO: OK|FALLA`; deja un JSON con todo, `access.log` y la salida de
`socks5d`. Código 0 solo si todo pasó.

Un escenario solo da `OK` si la carga que declara se ejerció (R-52): cada fase de ecos tiene que
tener 0 errores y al menos el 90 % de los ecos previstos (clientes × duración / período).

Para medir al proxy y no al generador (R-60; detalle en
[pruebas-de-carga.md](../../docs/pruebas-de-carga.md) §2):
- cada eco se mide desde cuándo tocaba enviarlo, no desde el envío real, así que una traba del proxy
  no se esconde detrás de los ecos que el generador no llegó a mandar;
- en cada fase el generador puede usar como mucho el 80 % de un core: si lo pasa, la fase no vale.
  Cada fase del JSON trae `cpu_generador_pct` y `cpu_proxy_pct`.

| Escenario | Carga (por defecto) | Criterio |
|-----------|---------------------|----------|
| 5 · backpressure | 50 clientes que piden la fuente y no leen + 50 que hacen un eco de 64 B cada 100 ms durante 30 s | Carga: cada cliente que no lee tiene bytes de la fuente en su cola antes y al final de la fase, ninguno ve un cierre ni un error del otro lado (`POLLRDHUP`, `POLLHUP`, `POLLERR`) antes, durante ni al final, el proxy informa al menos 50 túneles en cada muestra, y hay al menos la mitad de las muestras de `VmRSS` previstas. `VmRSS` del proxy ≤ base + conexiones × 2 buffers + 16 MiB; p99 de los ecos ≤ p99 directo + 100 ms; al final, 0 conexiones y los descriptores de base |
| 6 · DNS lento | los mismos ecos, 30 s sin DNS (fase A) y 30 s con 64 pedidos por nombre de 3 s en vuelo (fase B) | Carga: en cada muestra de la fase B, al menos una consulta lenta en vuelo en el DNS y al menos la mitad de los pedidos por nombre esperando; pedidos por nombre sin errores, al menos uno completado y ninguno pendiente al vencer el drenaje (3 × demora + 30 s). p99 de B ≤ p99 de A + 100 ms y ≤ p99 directo + 100 ms. Informativo: cuánto espera un nombre con el pool lleno |

Las corridas de 30 s por fase sirven para verificar el arnés. Para el informe, el diseño pide
calentamiento y cinco corridas de 2 a 3 minutos, informando mediana, p95, p99 y errores
([pruebas-de-carga.md](../../docs/pruebas-de-carga.md), §2, regla 7):

```sh
make clean && make CFLAGS="-O2 -g"
test/stress/corridas-finales.sh --out resultados/lote-1     # ~95 min: 5 corridas de 150 s por fase
```

- **Un directorio por lote** (R-57): `--out` tiene que no existir o estar vacío, y se reserva de forma
  atómica (`mkdir --out/.reserva`): si dos lanzadores usan el mismo, uno sale con 2 (R-59). Ahí quedan
  `lote.json` (commit, fecha y parámetros) y `corrida-1` … `corrida-5`, cada una con su `escenarios.json`.
- **Calentamiento dentro de cada corrida** (R-58): antes de cada escenario, 15 s de ecos directos y 15 s
  por el proxy que se descartan, y se espera que el proxy vuelva a 0 conexiones. Cada corrida arranca
  sus procesos, así que un calentamiento aparte no los calentaría. Si el calentamiento tiene errores o
  el proxy no vuelve a 0 conexiones en 30 s, ese escenario no se mide y la corrida falla (R-59).
- **Resumen** (`resumen-corridas.py`, `resumen.md` y `resumen.json`): exactamente las corridas del lote.
  Una corrida es válida si terminó con código 0, `socks5d` con 0, tiene las cinco fases con n,
  previstos y errores enteros (n > 0, 0 errores) y p50, p95 y p99 numéricos y finitos, y su commit y su
  carga son los del lote; si no, queda marcada con el motivo y el código de salida es 1. Un
  `lote.json` que no pide un entero positivo de corridas no es un lote (código 2, R-59). Una fila por corrida y fase, y la mediana de p50, p95 y p99 por
  fase sobre las corridas válidas. El criterio de aprobación sigue siendo el p99.

Lo que pide el §6 del diseño se registra antes y después de cada escenario: CPU (`utime` + `stime` de
`/proc/<pid>/stat`, lo mismo que mide `pidstat`) y `VmRSS` de cada proceso (proxy, generador, origen y
DNS), descriptores del proxy, las métricas de la administración, `ss -s` y los contadores
`TcpExtListenOverflows` y `TcpExtListenDrops` de `nstat`. **Alcance de la CPU:** es la del escenario
completo, incluida su línea base directa; sirve para ver quién trabaja (proxy, generador u origen), no
para medir el proxy en una sola fase. `ss` y `nstat` vienen con `iproute2`; si no están, el JSON dice
"no disponible".

A diferencia de los planes de JMeter, generador, proxy y origen comparten un espacio de red y no hay
`netem` (R-47): estos dos escenarios miden el aislamiento entre túneles dentro del proxy, no la red,
y así los puede correr cualquiera sin root.

## Reporte

```sh
jmeter -g resultados/concurrencia-500.jtl -o resultados/concurrencia-500/
```

Genera un reporte HTML con percentiles (p95, p99), errores y throughput por etiqueta. Los `.jtl` y los
reportes no se versionan: van al informe las curvas y sus conclusiones.

## Contrastar con las métricas del proxy (regla 6)

Tomar las métricas con el cliente antes y después de cada corrida:

```sh
./bin/client -P 8080 metrics
```

| JMeter | Métrica del proxy | Debe cumplirse |
|--------|-------------------|----------------|
| Muestras de `tasa.jmx` | `tunnels_total` (diferencia) | Iguales, salvo los errores |
| Hilos activos de `concurrencia.jmx` | `tunnels_current` durante la corrida | Iguales |
| Bytes recibidos de `throughput.jmx` | `bytes_o2c` (diferencia) | Iguales, más los encabezados HTTP |
| Errores | `replies_01` … `replies_08` | Explican los errores de conexión |
| Fin de la corrida | `conns_current`, `tunnels_current` | Vuelven a 0 |

Si no cuadran, la corrida se descarta.
