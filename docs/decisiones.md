# Decisiones de diseño

El enunciado deja ambigüedades a criterio del grupo. Este documento registra cómo se cerró
cada una y por qué. Es la base para las secciones de diseño y limitaciones del informe.
Cada decisión se puede revisar: si cambia, se edita acá en el mismo commit que cambia el código.

## 1. Resumen

| # | Punto | Decisión |
|---|-------|----------|
| 1 | Protocolo de administración | Texto por líneas sobre TCP |
| 2 | Credenciales de administrador | Variables de entorno, sin valor por defecto |
| 3 | Acceso sin autenticar | Configurable en caliente, apagado por defecto |
| 4 | Multiplexor | `epoll`, detrás de la API de `selector.h` |
| 5 | Resolución DNS | Pool de 32 hilos; se retiene el fd mientras resuelve |
| 6 | Buffers | Fuera del `struct`, 16 KiB por sentido, reservados al aceptar |
| 7 | Borrar un usuario conectado | Sus conexiones terminan normalmente |
| 8 | Cliente de administración | Interactivo |
| 9 | Escucha IPv4/IPv6 | Ambas por defecto |
| 10 | Exceso de clientes | Se pausa `accept` |
| 11 | Timeouts | Por etapa, configurables en caliente |
| 12 | SIGTERM / SIGINT | Cierre ordenado sin plazo global; la segunda señal corta |
| 13 | FQDN con varias IPs | Intento secuencial con plazos |
| 14 | Códigos de error SOCKS | Mapeo detallado |
| 15 | Destino = la propia administración | Prohibido (`0x02`) |
| 16 | Métricas | Definiciones propias; JMeter para medir desde afuera |
| 17 | Registro de acceso | `access.log`, una línea al conectar y otra al cerrar |
| 18 | Usuarios | ASCII imprimible; en memoria |
| 19 | Detección de POP3 (segunda entrega) | Por puerto de destino: 110 |
| 20 | Máximo de clientes | (límite de descriptores − 128) / 2; 5056 con 10240 |
| 21 | Umbral de p99 en pruebas de carga | 0 errores y p99 ≤ línea base + 100 ms |
| 22 | Cierre tras un error | Estado `LINGER`: cerrar escritura y descartar lo que llegue |
| 23 | E/S del handshake | Toda en `conn.c`; los módulos SOCKS no tocan sockets |
| 24 | Administración en un comodín | No arranca: `-L` tiene que ser una IP concreta |

## 2. Protocolo SOCKS

**Métodos de autenticación (3).** Se exige usuario y contraseña (`0x02`). El administrador puede
habilitar en caliente el acceso sin autenticar (`0x00`). Si está habilitado y el cliente ofrece
ambos, se elige `0x02` para conservar la identidad en el registro. Sin usuarios cargados y con
`0x00` apagado, nadie puede usar el proxy hasta que el administrador cree uno.
- *Descartado:* permitir `0x00` cuando no hay usuarios. Borrar el último abriría el proxy a todos.
- *Descartado:* no permitirlo nunca. Es menos flexible para pruebas.

**Saludo sin métodos (R-03).** Un saludo con `NMETHODS = 0` se toma como una lista vacía: ningún
método es aceptable, se responde `05 FF` y se cierra sin RST (decisión 22). Es lo que hacen microsocks
y go-socks5.
- *Descartado:* tratarlo como mal formado y cerrar sin responder. El RFC 1928 §3 dice que METHODS
  ocupa de 1 a 255 bytes, pero una respuesta explícita le dice más al cliente que un cierre.

**Campo RSV del pedido (R-05).** Si no vale `0x00`, como pide el RFC 1928 §4, se responde `0x01` y se
cierra. Es un campo reservado: aceptar cualquier valor podría hacer interpretar mal un pedido de otra
versión. microsocks hace lo mismo.
- *Descartado:* ignorarlo, como go-socks5 y 3proxy.

**GSSAPI.** El RFC 1928 lo exige, pero el enunciado solo pide RFC 1929. No se implementa: si es lo
único que ofrece el cliente se responde `0xFF`. Se declara como limitación.

**Comandos.** Solo CONNECT. BIND y UDP ASSOCIATE se responden con `0x07`.

**Varias IPs (13).** Se prueban en el orden de `getaddrinfo`, 5 s por intento y 20 s en total. Si
todas fallan se informa el error del último intento.
- *Descartado:* intentos en paralelo; consumen más descriptores.

**Códigos de error (14).** El RFC 1928 define los códigos pero no qué error del sistema corresponde
a cada uno. Se compararon tres implementaciones:

| Caso | microsocks | Tor | go-socks5 | Nosotros |
|------|-----------|-----|-----------|----------|
| `ECONNREFUSED` | 05 | 05 | 05 | **05** |
| `ENETUNREACH` | 03 | 04 | 03 | **03** |
| `EHOSTUNREACH` | 04 | 04 | 04 | **04** |
| Timeout | 06 | 06 | 04 | **06** |
| DNS: el nombre no existe | 01 | 04 | 04 | **04** |
| `ECONNRESET` | 01 | 05 | 04 | **05** |

Otros casos: `0x02` destino prohibido; `0x07` comando no soportado; `0x08` ATYP inválido o familia
no soportada; `0x01` falla temporal de DNS, falta de memoria o descriptores, pedido mal formado y todo
lo que no se nombra.

No hay un estándar para los errores que la tabla no cubre (R-08, R-35): se siguió a la implementación
que coincide con lo ya decidido.

| Caso | microsocks | go-socks5 | Nosotros | Por qué |
|------|-----------|-----------|----------|---------|
| `ENETDOWN` | 03 | 04 | **03** | Como `ENETUNREACH` |
| `EHOSTDOWN` | 01 | 04 | **04** | Como `EHOSTUNREACH` |
| DNS: el nombre existe sin direcciones (`EAI_NODATA`) | 01 | 04 | **04** | Como el nombre inexistente |
| DNS: falla definitiva (`EAI_FAIL`) | 01 | 04 | **04** | No es temporal: como el nombre inexistente |
| `EACCES`, `EPERM` (firewall local) | 01 | 04 | **01** | `0x02` queda para la política del proxy (15), y así `replies_02` no mezcla las dos cosas |

- Ante un error la conexión se cierra como máximo a los 10 s de detectado (RFC 1928, §6).
- Éxito: `BND.ADDR` y `BND.PORT` llevan la dirección local real (`getsockname`). Error: `0.0.0.0:0`.

**Destino prohibido (15).** Se responde `0x02` si el destino ya resuelto va al puerto de
administración y además es su misma IP (normalizada: `::ffff:127.0.0.1` es `127.0.0.1`), es
`0.0.0.0` o `::`, o es loopback y la administración escucha en un comodín (`policy.c`, R-11). Sin
esto, un usuario del proxy podría saltear la protección de que la administración escuche solo en
loopback. Con la decisión 24 la última regla no debería activarse nunca: queda como defensa por si
`main.c` cambia.

## 3. Entrada/salida y concurrencia

**epoll (4).** Se reemplaza el interior de `selector.c` sin cambiar `selector.h`. Con `select` el
límite era de unos 506 clientes: (1024 − ~12 descriptores propios) / 2. Con `epoll` el límite pasa
a ser el de descriptores del proceso. Cuidados:
- `EPOLLERR` y `EPOLLHUP` se informan aunque no se pidan: con `OP_NOOP` hay que quitar el fd de
  epoll, o el loop consume el 100 % de CPU.
- Puede haber eventos viejos de un fd ya cerrado en la misma tanda: cada registro lleva una
  generación en `data.u64`, y los eventos de otra generación se descartan.
- Usar `epoll_pwait` para conservar el aviso por señal de los trabajos bloqueantes.
- No acepta archivos regulares, por eso el log se escribe aparte.
- `selector_test.c` se adaptó y prueba estos casos; `conn_test.c` abre 600 túneles a la vez.

**DNS (5).** `getaddrinfo` corre en un pool de 32 hilos con una cola de 1024 pedidos y un plazo de
10 s (`dns_timeout_ms`, cambia con `SET`). Con la cola llena se responde `0x01` (falla temporal).
- *Descartado:* un hilo por consulta; con miles de clientes son miles de hilos.
- *Descartado:* `getaddrinfo_a`; es una extensión GNU.
- *Limitación:* 32 consultas lentas demoran a otros FQDN, pero no a los túneles abiertos.

Mientras resuelve, el fd del cliente queda abierto y sin interés. Si se cerrara, el kernel podría
reasignar ese número y el aviso del DNS llegaría a otra conexión. Si vence el plazo se responde el
error y se hace `shutdown`, que corta la conexión sin liberar el número; `close` se hace recién
cuando vuelve el hilo. Si la consulta todavía estaba en la cola se cancela y no hace falta retenerlo.

**Buffers (6).** Dos por conexión, 16 KiB cada uno, fuera del `struct` y reservados al aceptar. El
tamaño es configurable en caliente (mínimo 1 KiB; el mensaje más largo es el de autenticación, 513
bytes) y vale para conexiones nuevas. Si un buffer se llena se deja de leer de ese lado.
- *Descartado:* dentro del `struct`; el tamaño quedaría fijo al compilar.
- *Descartado:* buffer chico para el handshake y grande para COPY; ahorra poco y obliga a copiar los
  bytes sobrantes.

**Regla general.** TCP no conserva límites: los bytes que sobran de un mensaje quedan en el buffer
para el estado siguiente. `EAGAIN` no es un error.

**Cierre parcial.** Un EOF se propaga con `shutdown(SHUT_WR)` cuando se terminó de enviar lo
pendiente; el sentido inverso sigue copiando.

**Escritura optimista en el túnel.** En `COPY`, lo que se lee con `recv` se intenta enviar en el
mismo evento. El interés de escritura se pide solo si el `send` no aceptó todo (parcial o `EAGAIN`).
El buffer de envío del kernel casi nunca está lleno, así que esperar `EPOLLOUT` antes de cada `send`
costaba dos `epoll_ctl` y una vuelta de `epoll_pwait` por bloque, para un aviso que llegaba enseguida
(lo marcó la devolución de la cátedra con un strace). Además `copy.c` guarda el último interés de cada
fd y no llama al selector si no cambió. Así cada bloque queda en `epoll_pwait → recv → send`.
- *Descartado:* enviar solo en el evento de escritura; una vuelta del selector de más por bloque.

**Escucha (9).** Por defecto `::` con `IPV6_V6ONLY=0`, que acepta IPv4 e IPv6. Si el sistema no
tiene IPv6 se usa `0.0.0.0`. Cambia el default de `args.c`. La administración sigue en `127.0.0.1`
y acepta IPv6 con `-L`. En los registros `::ffff:1.2.3.4` se muestra como `1.2.3.4`.

**Exceso de clientes (10).** Se quita `OP_READ` del socket pasivo y se repone al liberarse lugar. Si
se siguiera intentando con `EMFILE`, el loop giraría sin parar.

**Máximo de clientes (20).** Se calcula al arrancar:

```text
máximo = (límite de descriptores − 128) / 2
```

- *Límite de descriptores:* cuántos puede abrir el proceso (`RLIMIT_NOFILE`, `ulimit -n`).
- *Dividido 2:* cada cliente usa dos sockets, cliente–proxy y proxy–destino.
- *Menos 128:* reserva para el resto. Es una estimación del grupo, redondeada; no sale del enunciado:

| Uso | Aproximado |
|-----|-----------|
| stdin, stdout, stderr, epoll, sockets pasivos y logs | 10 |
| 32 hilos DNS, hasta 2 sockets cada uno | 64 |
| Sesiones de administración | 16 |
| Margen | 38 |
| **Total** | **128** |

Resultados según el límite:

| Descriptores | Clientes | Buffers (32 KiB por cliente) |
|--------------|----------|------------------------------|
| 1024 (soft habitual) | 448: **no alcanza los 500 exigidos** | 14 MiB |
| 1128 | 500 | 16 MiB |
| 10240 | 5056 | 158 MiB |
| 1048576 | 524224 | 16 GiB: excesivo |

Por eso:
1. Al arrancar se lleva el límite a 10240 con `setrlimit`, o al máximo permitido (hard) si es menor.
   Si ya es mayor, se usa 10240 para el cálculo.
2. Se aplica la fórmula.
3. Si el resultado es menor que 500 se avisa al arrancar.
4. El administrador puede cambiar el máximo en caliente, sin pasar lo que da la fórmula.

Al llegar al máximo se aplica la decisión 10.

**Cierre tras un error (22).** Cerrar un socket con bytes sin leer manda RST y el cliente puede perder la
respuesta. Después de un error se cierra la escritura y se descarta lo que llegue, hasta el EOF o 2 s.
Junto con el envío de la respuesta (6 s) queda dentro de los 10 s del RFC 1928.

**E/S del handshake (23).** `conn.c` lee y escribe; los módulos SOCKS solo interpretan buffers y deciden
el estado siguiente. Las lecturas y escrituras parciales quedan en un solo lugar y los parsers se
prueban sin red. Ver [contratos.md](contratos.md).

**Timeouts (11).** Configurables con `SET`: handshake 10 s, DNS 10 s, conexión 5 s por intento y
20 s en total, inactividad 300 s. Fijos: envío de la respuesta 6 s y `LINGER` 2 s. El loop despierta
al menos cada 1 s y revisa los plazos como mucho cada 250 ms.

**Señales (12).** SIGTERM o SIGINT: `main` saca los dos sockets pasivos del selector y los cierra, así
un cliente nuevo recibe el rechazo (`ECONNREFUSED`) en el acto en lugar de quedar en el backlog. Las
conexiones SOCKS y las sesiones de administración ya aceptadas siguen hasta terminar, sin plazo
global: el servidor sale cuando `conn_count() + mng_count()` llega a 0. Cada una conserva sus
plazos (handshake 10 s, inactividad 300 s; en administración, 30 s para autenticarse y 10 min de
inactividad), así que una conexión colgada no retiene el cierre para siempre; una con tráfico, sí,
y para eso una segunda señal cierra de inmediato. SIGPIPE se ignora.
- *Descartado (R-63):* un plazo global de 5 s, la versión anterior. Cortaba las descargas largas, y
  la cátedra observó que la consigna pide esperar a que terminen las conexiones.
- *Descartado:* cortar las sesiones de administración al salir. El cierre promete esperar a todas
  las conexiones.

## 4. Administración

**Protocolo (1).** TCP, porque con UDP habría que construir la confiabilidad. Texto ASCII, un
comando por línea terminada en `\r\n`, de 1024 bytes como máximo. Respuestas `+OK` o `-ERR código`;
las listas terminan con una línea `.`. El servidor saluda primero e informa la versión.
- *Descartado:* binario; es más compacto pero más difícil de depurar.

**Credenciales (2).** El administrador es distinto de los usuarios del proxy. Sus credenciales se
leen del entorno, en servidor y cliente. Si faltan, el servidor no arranca. Por línea de comandos
quedarían visibles en `ps`.

**Cifrado.** No hay. Escucha en loopback; el acceso remoto se hace por un túnel SSH. Limitación.

**Administración en un comodín (24).** Si `-L`, ya interpretada y normalizada, es `0.0.0.0` o `::`, el
servidor termina al arrancar con código 1 y un mensaje (R-11, opción D). Se valida el `sockaddr` y no
el texto: `getaddrinfo` también acepta `0`, `0.0`, `0::0` o `::ffff:0.0.0.0`. Así no hace falta
definir qué destinos son "locales" para la regla 3 de la decisión 15.
- *Descartado:* tomar como locales las interfaces al arrancar (`getifaddrs`, no es POSIX y queda
  vieja si cambia una IP), verificar después de conectar (la conexión a la administración llega a
  ocurrir) o consultar la tabla de rutas (demasiado complejo).
- *Limitación:* `-L` puede ser una IP concreta que no sea loopback (por ejemplo, la de la LAN).
  Funciona, pero la administración queda expuesta en esa interfaz sin cifrado.

**Cliente (8).** Un subcomando por invocación (`client add-user pablito pass1234`, `del-user`,
`passwd`, `users`, `metrics`, `config`, `set`): el usuario no escribe el protocolo, el cliente lo arma
y muestra la respuesta para una persona (confirmaciones breves, un usuario por línea, errores con el
código del protocolo) o para un script (`metrics` y `config` en `clave valor`). Cada invocación es
una sesión: saludo, `AUTH` con las credenciales del entorno, el comando y `QUIT`.
- *Operandos:* se validan antes de conectar (no vacíos, solo `0x21`–`0x7E`, la línea en 1022 bytes),
  así un operando no puede agregar argumentos ni otro comando. Las reglas propias de los usuarios
  (el `:`) las valida el servidor.
- *Transporte:* socket no bloqueante con `poll` (`connect` con `EINPROGRESS` y `SO_ERROR`, envíos y
  lecturas parciales) y un único plazo de 10 s, con `CLOCK_MONOTONIC`, para toda la sesión, mirado en
  cada vuelta aunque la E/S avance sin esperar. `-L` acepta solo IPs numéricas, como el servidor: sin
  DNS, nada queda fuera del plazo.
- *Respuestas:* se validan antes de interpretarlas: CRLF, solo `0x20`–`0x7E`, `+OK` y `-ERR CÓDIGO`
  como tokens completos (`+OKAY` o `-ERR` sin código no confirman nada), el punto final de las listas
  y los valores decimales de las métricas conocidas. Una respuesta mal formada da 3.
- *Códigos de salida:* 0 completo; 1 el servidor rechazó el subcomando; 2 uso incorrecto; 3 sin
  sesión o sin resultado confirmado (también `BUSY` o `TIMEOUT` antes de la respuesta, y un `-ERR`
  en el saludo o en `AUTH`). Fijado el 0 o el 1, una falla en el `QUIT` no lo cambia: así no se
  repite una operación que el servidor ya confirmó.
- *Descartado (R-64):* el cliente interactivo que mandaba cada línea de stdin tal cual. La cátedra
  observó que el usuario no debería tener que hablar en el formato del protocolo.

**Argumentos.** Vale `args.c`: `-p` es SOCKS y `-P` administración (el ejemplo del enunciado usa
`-p` para administración). El cliente usa los mismos `-L` y `-P`.

**Usuarios (18).** Nombre y contraseña en ASCII imprimible, sin espacios ni `:` (`args.c` separa en
el primer `:`). Se guardan en memoria, en texto plano y sin persistencia. Limitación.

**Borrado (7).** Las conexiones abiertas del usuario borrado siguen hasta terminar. Cada conexión
guarda una copia del nombre, no un puntero.

## 5. Métricas, registros y pruebas

**Métricas (16).** Volátiles.
- *Históricas:* cada `accept` exitoso.
- *Concurrentes:* desde el `accept` hasta el cierre. Aparte se cuentan los túneles activos.
- *Bytes:* los aceptados por `send` en COPY, por sentido. No incluye el handshake.
- *Extra:* fallos de autenticación, respuestas por código, pico de concurrencia, líneas de registro
  perdidas y uptime.

JMeter no las reemplaza: mide desde afuera y sirve para contrastarlas. Ver
[pruebas-de-carga.md](pruebas-de-carga.md).

**Registro de acceso (17).** `access.log`, en UTC. Una línea al conectar (o fallar) y otra al cerrar:
fecha, usuario, IP y puerto de origen, FQDN, IP y puerto de destino, resultado y bytes. El puerto de
origen hace falta para identificar al cliente detrás de un NAT. Se usa un buffer de 1 MiB que se
vuelca en cada vuelta del loop; si se llena, se vuelca antes de seguir. Si el disco falla se cuentan
las líneas perdidas.
- *Limitación:* el volcado es un `write` desde el hilo principal, así que un disco lento frena a
  todo el proxy. Con un disco local no se nota; en el disco de Windows desde WSL llegó a ~1 s
  (R-61).

**POP3 (19, segunda entrega).** Se analizan solo las conexiones cuyo puerto de destino es el 110. En
ellas se buscan `USER` y `PASS` y se mira si el servidor respondió `+OK` o `-ERR`, para registrar si
las credenciales eran válidas. Un comando puede llegar partido en varias lecturas. `-N` lo desactiva.
- *Motivo:* costo casi nulo para el resto del tráfico y menor complejidad.
- *Descartado:* detectar por contenido (saludo `+OK`). Ve otros puertos, pero inspecciona el inicio de
  todas las conexiones y puede confundirse con protocolos que saludan igual.
- *Limitación:* no se detecta POP3 en otro puerto. Tampoco STLS ni POP3S, que van cifrados.

**Umbral de p99 (21).** El p99 es el tiempo dentro del cual se respondió el 99 % de los pedidos. Un
escalón se aprueba con 0 errores y p99 ≤ línea base + 100 ms. Detalle en
[pruebas-de-carga.md](pruebas-de-carga.md), §5.

## 6. Puntos pendientes

No bloquean la estructura.

**Resuelto:** los comandos de administración están especificados en
[protocolo-mng.txt](protocolo-mng.txt), y el plazo y la cola del DNS se confirmaron (decisión 5).

**Para consultar a la cátedra**
- Fecha límite y significado de "segunda entrega" (¿recuperatorio u obligatoria?).
- Si falta el parche `0002`.
- Plataforma donde se corrige.
- Si `check` requiere aprobación.
- Qué uso de IA se permite y cómo declararlo.

## 7. Problemas conocidos en el código provisto

| Dónde | Problema |
|-------|----------|
| `selector.c`, `selector_fd_set_nio` | Usa `F_GETFD` donde corresponde `F_GETFL`. **Corregido** |
| `selector.c`, `selector_register` | Compara `ufd > fd_size`; con `ufd == fd_size` no agranda. **Corregido** |
| `selector.c`, `handle_block_notifications` | Llamaba a los handlers con el mutex tomado: deadlock con un pool de hilos. **Corregido** |
| `selector.c`, `selector_thread` | Se escribía en cada vuelta mientras otros hilos la leían. **Corregido** |
| `selector.c`, `conf` | Era global y chocaba con cualquier otra `conf` al enlazar. **Corregido** |
| `parser.c`, `parser_feed` | Compara `int` con `unsigned` (`-Wsign-compare`). **Corregido** |
| `parser.c`, `classes` | Tiene 255 lugares (`[0xFF]`) y se indexa con un byte: con 0xFF lee fuera. El servidor no usa `parser` |
| `netutils.c`, `sockaddr_to_human` | Escribe `::1:80`, ambiguo. Usar `addr_to_str` |
| `netutils.c`, `sockaddr_to_human` | `strncat` recibe el tamaño total en lugar de lo que queda: puede escribir fuera. No se usa |
| `netutils.c` | `sock_blocking_*` son bloqueantes: no usar en el loop |
| `socks5nio.c` (ejemplo) | Trata todo `recv <= 0` como error, incluido `EAGAIN` |
| `socks5nio.c` (ejemplo) | `socksv5_done` aborta si un fd no estaba registrado |
| `main.c` (ejemplo) | Escucha solo en IPv4, con backlog 20 |

## Fuentes

- [RFC 1928](https://www.rfc-editor.org/rfc/rfc1928), [RFC 1929](https://www.rfc-editor.org/rfc/rfc1929)
- [microsocks](https://github.com/rofl0r/microsocks/blob/master/sockssrv.c),
  [Tor](https://gitlab.torproject.org/tpo/core/tor/-/blob/main/src/core/or/reasons.c),
  [go-socks5](https://github.com/armon/go-socks5/blob/master/request.go)
- [epoll_ctl(2)](https://man7.org/linux/man-pages/man2/epoll_ctl.2.html),
  [epoll(7)](https://man7.org/linux/man-pages/man7/epoll.7.html)
- Apuntes de la cátedra: Sockets, Sockets no bloqueantes, Alternativa asincrónica a `getaddrinfo`
