# Pruebas de carga

El enunciado (§2.3) pide informar la máxima cantidad de conexiones simultáneas y cómo se degrada el
throughput. La cátedra advirtió que muchas pruebas terminan midiendo **la capacidad del sistema
operativo de generar pedidos** y no la del servidor de responderlos. Este documento define cómo
evitarlo.

Estado: se corrieron todos los escenarios. Los de JMeter (1 a 4 y 7), en el §8; los de scripts (5 y
6, `test/stress/escenarios.py`), en el §9.

## 1. Cómo se mide mal

| Parece medir | En realidad mide | Por qué |
|--------------|------------------|---------|
| "Acepta 5000 conexiones" | El kernel | Completa el handshake TCP sin que el servidor llame a `accept` (hasta llenar el backlog) |
| "Envié 1 GB/s" | Buffers del kernel | Un `send` exitoso no implica que el proxy haya leído los datos |
| "Soporta 450 conexiones/s" | Puertos efímeros | ~28.000 puertos / 60 s de TIME_WAIT ≈ 470/s hacia un mismo destino, si no se reutilizan |
| "Se satura en 800 usuarios" | JMeter | Usa un hilo por usuario y agota CPU o memoria |
| "Throughput altísimo" | Loopback | No hay red de por medio y la MTU es de 64 KiB |
| "Latencia baja" | Un generador que espera | Si el proxy se frena, el generador envía menos y oculta el problema |

## 2. Reglas para que un resultado valga

1. **Contar de punta a punta.** Una conexión existe cuando pasó saludo, autenticación y CONNECT, y
   volvió un eco del servidor de origen.
2. **Medir siempre la línea base.** La misma prueba sin proxy. Si ambas se frenan en el mismo punto,
   el límite no es del proxy.
3. **Aislar recursos.** Un core para el proxy y otros para generador y origen (`taskset`). Mejor
   aún, máquinas separadas.
4. **Demostrar quién se satura.** El límite es del proxy si su core está cerca del 100 % y al
   generador y al origen les sobra. Si no, se informa como límite del entorno.
5. **Tasa fija** en las pruebas de latencia (timer de throughput de JMeter), verificando que la
   alcanzó.
6. **Contrastar.** Túneles y bytes según JMeter, el origen y las métricas del proxy. Si no cuadran,
   la corrida se descarta. Las definiciones están en [decisiones.md](decisiones.md), §5.
7. **Repetir.** Calentamiento, 2 a 3 minutos por corrida, 5 corridas. Informar mediana, p95, p99 y
   errores. Excepción: los escenarios de JMeter (1 a 4 y 7) se corren **una vez**. Cada escalón ya
   tiene su línea base y miles de muestras, y repetirlos cinco veces llevaría unas 15 horas
   (decisión del grupo, 2026-12-06).

### Cómo lo cumplen los scripts de los escenarios 5 y 6

Cada salvaguarda apunta a una fila del §1. Si una no se cumple, la fase no vale y el escenario da
`FALLA`, aunque las latencias parezcan buenas.

| Riesgo | Salvaguarda en `escenarios.py` |
|--------|--------------------------------|
| Un generador que espera oculta las trabas del proxy | Ecos a tasa fija, cada uno **medido desde cuándo tocaba enviarlo** y no desde el envío real: si el proxy se traba, los ecos atrasados suman esa espera (R-60). Además cada fase exige el 90 % de los ecos previstos (R-52) |
| Medir la CPU o el planificador del generador | En cada fase medida el generador usa como mucho el **80 % de un core**; cada fase informa su CPU y la del proxy (R-60) |
| Atribuirle al proxy un límite del entorno | Los criterios son **relativos y con el mismo generador**: por el proxy contra directo al origen, y en el 6, fase B (DNS lento) contra fase A (sin DNS). Lo que aporta el entorno se cancela |
| Declarar una carga que no se ejerció | Se verifica la carga: en el 5, que los clientes que no leen tengan bytes en cola y sigan abiertos; en el 6, que haya consultas lentas en vuelo y pedidos por nombre esperando (R-52, R-55) |
| Comparar contra procesos fríos | Calentamiento dentro de cada corrida, que se descarta (R-58) |

Límite que se declara: generador, proxy y origen comparten una máquina y un espacio de red, sin
`netem` (R-47). Estos dos escenarios miden el aislamiento entre túneles dentro del proxy, no la red
ni el máximo de conexiones.

## 3. Entorno

Tres *network namespaces*: generador, proxy y origen. Los arma `test/stress/netns.sh` (uso en
[test/stress/README.md](../test/stress/README.md)).

- Cada uno tiene su IP. Java excluye a localhost de SOCKS por defecto (a confirmar): con un destino
  local la prueba no pasaría por el proxy.
- `tc netem` agrega demora para simular una red.
- Varias IPs de cliente y varios puertos de origen evitan agotar los puertos efímeros en los dos
  tramos (cliente–proxy y proxy–origen).
- El origen sirve desde memoria, sin disco.
- Revisar `ulimit -n` en los tres procesos.

**Compilación.** El Makefile usa `-O2 -g` por defecto, que es con lo que se mide. Sin ASan:

```sh
make clean && make
```

Los flags obligatorios (`-std=c11`, `-pthread`, `_POSIX_C_SOURCE`) están aparte y no se pierden.

## 4. JMeter

- JMeter 5.6.3 requiere Java 8 y recomienda Java 17. Siempre sin interfaz (`-n`).
- El campo de proxy del sampler y la opción `-H` son para proxies **HTTP**. Para SOCKS se usan las
  propiedades de la JVM:

```sh
jmeter -n -t plan.jmx -l resultados.jtl -DsocksProxyHost=IP_PROXY -DsocksProxyPort=1080
```

- **La autenticación.** La documentación de Java menciona `java.net.socks.username` y
  `java.net.socks.password`, pero el código de Java 8 consultado usa un `Authenticator`. Los planes
  lo definen con un script JSR223 en el setUp, y funciona: `access.log` muestra el usuario y
  `auth_failed` queda en 0.
- Comprobar con `access.log` que el tráfico pasa por el proxy.
- Si JMeter se satura antes que el proxy, hace falta un generador propio (epoll o asyncio) para el
  escenario 1.
- No controla el envío de a 1 byte, el cierre parcial ni el `0xFF`: eso va con `nc` y scripts.

## 5. Escenarios

| # | Pregunta | Prueba | Herramienta |
|---|----------|--------|-------------|
| 1 | ¿Máximo simultáneo? | Escalones de 100, 250, 500, 1000, 2000…; cada túnel hace eco cada 5 s. Corte: primer error o p99 sobre el umbral (ver abajo) | JMeter, luego generador propio |
| 2 | ¿Túneles nuevos por segundo? | Handshake completo + eco + cierre | JMeter |
| 3 | ¿Cómo se degrada el throughput? | 1, 10, 50, 100, 250 y 500 descargas: total, por túnel y mínimo/máximo | JMeter |
| 4 | ¿Es justo? | Ecos chicos con 100 descargas de fondo | JMeter |
| 5 | ¿Funciona el backpressure? | Clientes que no leen: la memoria queda acotada y los demás siguen | Script |
| 6 | ¿El DNS bloquea? | Servidor DNS local lento + ecos a una IP: su p99 no debe cambiar | Script (JMeter no puede controlar el DNS) |
| 7 | ¿Hay fugas? | 1 hora; al final los descriptores y la memoria vuelven al nivel inicial | JMeter |

En el 6, con el pool de 32 hilos lleno se demoran otros FQDN, pero no los túneles abiertos. Se
informa como limitación.

### Umbral del escenario 1

El **p99** es el tiempo dentro del cual se respondió el 99 % de los pedidos. Muestra a los que
esperaron mucho, que el promedio oculta: si 98 ecos tardan 1 ms y 2 tardan 1 s, el promedio es ~21 ms
pero el p99 es 1 s.

Sin umbral, un proxy con 5000 conexiones que tarda 20 s en responder parecería soportarlas. Ejemplo
con números inventados y una línea base de 2 ms:

| Túneles | Errores | p99 | ¿Soporta? |
|---------|---------|-----|-----------|
| 1000 | 0 | 8 ms | Sí |
| 2000 | 0 | 60 ms | Sí |
| 3000 | 0 | 4200 ms | No, aunque no haya errores |

**Criterio:** un escalón se aprueba con **0 errores** y **p99 ≤ línea base + 100 ms**.

- La línea base es la misma prueba, con la misma cantidad de conexiones y sin proxy. Depende de la
  máquina y de la red: con 20 ms de demora simulada, exigir 10 ms sería imposible.
- Los 100 ms son un criterio elegido por el grupo.
- Se fija antes de medir con el proxy y no se ajusta después de ver los resultados.

## 6. Qué registrar en cada corrida

- CPU y memoria por proceso: `pidstat`.
- Sockets y TIME_WAIT: `ss -s`.
- Desbordes de la cola de `accept`: `nstat` (`TcpExtListenOverflows`, `TcpExtListenDrops`).
- Descriptores abiertos: `ls /proc/<pid>/fd | wc -l`.
- Métricas del proxy antes y después.
- Commit, flags de compilación, CPU, kernel y `ulimit -n`.

## 7. Cómo presentarlo en el informe

Curvas **con y sin proxy** de throughput, p99 y CPU del proxy contra cantidad de túneles, más la
conclusión con su evidencia:

> El límite fue X porque el core del proxy llegó a N % mientras el generador usaba M %.

## 8. Resultados de JMeter (2026-12-06)

Corridos con `test/stress/jmeter.sh`: una vez cada escalón (regla 7), 180 s por corrida, 10 ms de
netem por namespace, proxy en el core 1, origen en el 2 y JMeter del 4 al 11 (i5-12400, WSL2,
kernel 6.6). Binario `-O2 -g` con el código de `7187258`. Latencias en ms. Los datos crudos quedan en
`test/stress/resultados/` (fuera del repositorio): `jmeter-1` (escenarios 4 y 7), `jmeter-2` (2 y 3,
repetidos tras R-61 y R-62) y `jmeter-3` (1, con 5000 y 6000 túneles). El 1 hasta 4000 túneles es de
`jmeter-1`.

**Resumen.** El proxy sostiene **5056 túneles simultáneos**, que es su tope configurado: lo fija el
presupuesto de 10240 descriptores (`CONFIG_FD_TARGET`), no la CPU. El throughput total por el proxy
llega a ~680 MiB/s y baja a ~410 MiB/s con 500 descargas; ahí el límite sí es el núcleo del proxy.
No hay fugas en una hora con altas y bajas continuas.

### Escenario 1: túneles simultáneos

| Túneles | p99 eco directo | p50 / p99 eco proxy | Establecimiento p99 proxy | CPU proxy | Veredicto |
|---:|---:|---|---:|---:|---|
| 100 a 2000 | 21 | 40 / 41 | 158 a 176 | ≤ 3 % | OK |
| 4000 | 21 | 40 / 43 | 171 | 5 % | OK |
| 5000 | 21 | 40 / 41 | 167 | 5 % | OK |
| 6000 | 21 | 40 / 44 (los admitidos) | – | 7 % | Tope: entran 5056 |

Con 6000, `conns_peak` llega a 5056 = `max_clients` y el proxy deja de aceptar. Los 944 restantes
esperan en la cola de `accept` hasta el plazo de 10 s de JMeter (8496 errores al reintentar), y los
5056 admitidos no se enteran: su eco sigue en p99 44 ms. **Límite: configuración, no el proxy**; el
núcleo del proxy no pasó del 7 % y el generador del 42 %. Subir `CONFIG_FD_TARGET` sube el tope.

### Escenario 2: túneles nuevos por segundo

| Pedida | Lograda directo / proxy | p50 / p99 proxy | CPU proxy | Veredicto |
|---:|---|---|---:|---|
| 50/s | 50 / 50 | 141 / 151 | 1 % | OK |
| 100/s | 97 / 97 | 141 / 154 | 2 % | OK |
| 200/s | 195 / 193 | 141 / 161 | 4 % | OK |
| 400/s | 325 / 323 | 141 / 160 | 6 % | No concluye |

En 400/s ni la línea base llega a la tasa: el tope de ~325/s es de JMeter (su timer de throughput),
no del proxy, que la iguala con 6 % de CPU y el mismo p99. Cada túnel tarda ~140 ms por el proxy
contra ~40 directo: son los dos RTT extra del saludo y el CONNECT, por diseño. Medir más arriba
requiere otro generador.

### Escenario 3: throughput de descargas

| Descargas | Directo (MiB/s) | Proxy (MiB/s) | Proxy / directo | Por túnel proxy mín / mediana | Núcleo del proxy (softirq) | CPU generador |
|---:|---:|---:|---:|---|---:|---:|
| 1 | 103 | 88 | 0,85 | 89,8 / 91,8 | 10 % (6 %) | 15 % |
| 10 | 1072 | 683 | 0,64 | 10,3 / 79,1 | 94 % (60 %) | 154 % |
| 50 | 2964 | 662 | 0,22 | 9,8 / 14,0 | 100 % (66 %) | 160 % |
| 100 | 2978 | 618 | 0,21 | 5,2 / 6,6 | 100 % (64 %) | 163 % |
| 250 | 2842 | 469 | 0,16 | 1,8 / 2,0 | 100 % (66 %) | 164 % |
| 500 | 2610 | 408 | 0,16 | 0,8 / 0,9 | 100 % (65 %) | 176 % |

**Límite: el núcleo del proxy.** Desde 10 descargas está entre 94 y 100 %, mientras al generador
(8 cores) y al origen (≤ 27 %) les sobra. Unos dos tercios de ese núcleo son softirq: el kernel
entrega en el núcleo del que envía los paquetes por veth y netem, así que con todo en una máquina el
proxy paga también la red simulada. Con más túneles el total baja (683 → 408 MiB/s), probablemente
porque cada vuelta del loop mueve menos bytes por evento. El reparto es parejo: el mínimo por túnel
queda cerca de la mediana (0,8 contra 0,9 con 500). El máximo, que no se muestra, es de los primeros
túneles, que durante la rampa de 10 s descargan casi solos.

### Escenario 4: justicia

| Corrida | Ecos | p50 / p95 / p99 eco | Descargas completas | Veredicto |
|---|---:|---|---:|---|
| Proxy, sin descargas | 3230 | 40 / 41 / 41 | – | |
| Proxy, 100 descargas de fondo | 3216 | 48 / 58 / 62 | 1042 | OK (+21 ms) |
| Directo, 100 descargas de fondo | 3070 | 104 / 114 / 118 | 5621 | Referencia |

Con 100 descargas de fondo, que en el escenario 3 llenan el núcleo del proxy, un eco tarda 21 ms más
en el p99: las descargas no acaparan el loop. Directo es peor porque las descargas van ~5 veces más
rápido y llenan el bridge.

### Escenario 7: fugas

Una hora con 500 túneles largos (eco cada 5 s) y 50 túneles cortos por segundo: 178 522 túneles, 0
errores (largos p99 44 ms, cortos p99 155 ms), 0 conexiones al final, descriptores 8 antes y 8 al
final, `VmRSS` 2048 KiB antes, 7184 de máximo, 2188 al final y 16 KiB de crecimiento en régimen.
CPU del proxy ≤ 2 %. **Sin fugas.**

Los escenarios 4 y 7 se corrieron antes de R-61, con los registros en el disco de Windows. Esa
traba solo podía empeorar los números del proxy, y los dos aprobaron igual.

## 9. Resultados de los escenarios 5 y 6 (2026-12-08)

Corridos con `test/stress/corridas-finales.sh`: 5 corridas, 150 s por fase y 15 s de calentamiento
descartados antes de cada escenario (regla 7). Carga por corrida: 50 clientes de eco de 64 B cada
100 ms (75 000 ecos por fase), 50 clientes que no leen y 64 pedidos por nombre de 3 s. Otra máquina
que la del §8: i7-11370H, WSL2, kernel 6.18, solo loopback y sin netem (§2, límite que se declara);
por eso los valores absolutos no se comparan con los de JMeter, solo los criterios relativos. Binario
`-O2 -g` con el código de `bd3230d`. Los datos crudos quedan en `~/protos-lote-1/` (fuera del
repositorio): `resumen.md`, `resumen.json` y `corrida-1` … `corrida-5`.

**Resumen.** Las 5 corridas son válidas y dieron `RESULTADO: OK` en los dos escenarios. Los clientes
que no leen no hacen crecer la memoria del proxy y un DNS lento no demora a los túneles abiertos.

Mediana de las 5 corridas, en ms (0 errores en todas las fases):

| Fase | p50 | p95 | p99 |
|---|---:|---:|---:|
| 5 · directo | 2,93 | 5,09 | 5,94 |
| 5 · por el proxy, con 50 clientes que no leen | 1,99 | 4,16 | 7,50 |
| 6 · directo | 3,19 | 5,21 | 6,23 |
| 6 · fase A (sin DNS) | 1,64 | 3,64 | 5,31 |
| 6 · fase B (64 consultas DNS de 3 s en vuelo) | 1,91 | 4,16 | 4,81 |

### Escenario 5: backpressure

`VmRSS` del proxy: 3,0 MiB de base y 4,3 MiB de máximo en las 5 corridas, contra un límite de
22,2 MiB (base + 100 conexiones × 2 × 16 KiB + 16 MiB). Los 50 clientes que no leen tuvieron bytes en
cola antes y al final de la fase (cola mínima de 124 KiB) y ninguno vio un cierre; el proxy informó
al menos 50 túneles en cada muestra. Con el buffer lleno deja de leer de la fuente y TCP la frena.
El p99 de los ecos por el proxy queda 1,6 ms por encima del directo en la mediana; el peor de una
corrida fue 19,6 ms (corrida 2), muy por debajo del margen de 100 ms. Que el p50 por el proxy dé menos
que el directo es ruido de loopback: las diferencias son de 1 ms. CPU del proxy en la fase ≤ 2,6 %.
**Backpressure correcto.**

### Escenario 6: DNS lento

En cada muestra de la fase B hubo entre 60 y 64 consultas lentas en vuelo en el DNS y los 64 pedidos
por nombre esperando: los 32 hilos del resolver ocupados y el resto en la cola. El p99 de la fase B
(4,81) no supera al de la A (5,31): los túneles abiertos no se demoran. Lo que espera es cada nombre
nuevo: un pedido por nombre tardó p50 6,0 s y como máximo 6,2 s (dos turnos de 3 s), sin errores y
sin pendientes al drenar. CPU del proxy en la fase ≤ 3,6 %. **Aislamiento correcto.**

## Fuentes

- [Proxies en Java](https://docs.oracle.com/javase/8/docs/technotes/guides/net/proxies.html),
  [propiedades de red](https://docs.oracle.com/javase/8/docs/api/java/net/doc-files/net-properties.html),
  [SOCKS en JDK 8](https://github.com/openjdk/jdk8u/blob/master/jdk/src/share/classes/java/net/SocksSocketImpl.java)
- [JMeter](https://jmeter.apache.org/download_jmeter.cgi)
