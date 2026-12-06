# Pruebas de carga

El enunciado (§2.3) pide informar la máxima cantidad de conexiones simultáneas y cómo se degrada el
throughput. La cátedra advirtió que muchas pruebas terminan midiendo **la capacidad del sistema
operativo de generar pedidos** y no la del servidor de responderlos. Este documento define cómo
evitarlo.

Estado: los escenarios 5 y 6 están automatizados (`test/stress/escenarios.py`) y se corrieron con
fases cortas para validar el arnés; faltan sus corridas finales y los escenarios con JMeter.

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

**Compilación.** El Makefile usa `-O0` por defecto. Para medir, usar `-O2` y sin ASan:

```sh
make clean && make CFLAGS=-O2
```

Los flags obligatorios (`-std=c11`, `-pthread`, `_POSIX_C_SOURCE`) están aparte y no se pierden.

## 4. JMeter

- JMeter 5.6.3 requiere Java 8 y recomienda Java 17. Siempre sin interfaz (`-n`).
- El campo de proxy del sampler y la opción `-H` son para proxies **HTTP**. Para SOCKS se usan las
  propiedades de la JVM:

```sh
jmeter -n -t plan.jmx -l resultados.jtl -DsocksProxyHost=IP_PROXY -DsocksProxyPort=1080
```

- **Lo primero a probar es la autenticación.** La documentación de Java menciona
  `java.net.socks.username` y `java.net.socks.password`, pero el código de Java 8 consultado usa un
  `Authenticator` y hay reportes de fallas. Si no funciona, definirlo con un script JSR223.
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

## Fuentes

- [Proxies en Java](https://docs.oracle.com/javase/8/docs/technotes/guides/net/proxies.html),
  [propiedades de red](https://docs.oracle.com/javase/8/docs/api/java/net/doc-files/net-properties.html),
  [SOCKS en JDK 8](https://github.com/openjdk/jdk8u/blob/master/jdk/src/share/classes/java/net/SocksSocketImpl.java)
- [JMeter](https://jmeter.apache.org/download_jmeter.cgi)
