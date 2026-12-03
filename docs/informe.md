# Informe — Proxy SOCKSv5

**Trabajo Práctico Especial — Protocolos de Comunicación (ITBA), 2º cuatrimestre 2026**

Grupo X: Santi (A, núcleo de E/S) · Tony (B, protocolo SOCKS) · Mats (C, administración, métricas y
registro)

Fecha de entrega: _completar_

<!--
CÓMO USAR ESTA PLANTILLA

- Las secciones van en el orden que exige el enunciado (§3.a); no reordenarlas.
- Entre paréntesis está quién escribe cada parte: quien implementó esa funcionalidad
  (docs/division-trabajo.md §1 y §4). El responsable de la sección (§3 de ese documento)
  unifica el estilo y revisa que no falte nada.
- Los comentarios como este son guías: dicen qué poner y de dónde sacarlo. No se ven en el
  PDF, pero conviene borrarlos al terminar cada parte.
- Mucho ya está escrito en docs/: decisiones.md, contratos.md, protocolo-mng.txt y
  pruebas-de-carga.md. Resumir y citar; no copiar entero.
- Para generar el PDF: pandoc docs/informe.md -o informe.pdf (requiere LaTeX).
-->

---

## 1. Índice (Mats)

<!-- Actualizar al final, cuando estén todas las secciones. -->

1. Índice
2. Descripción detallada de los protocolos y aplicaciones desarrolladas
3. Problemas encontrados durante el diseño y la implementación
4. Limitaciones de la aplicación
5. Posibles extensiones
6. Conclusiones
7. Ejemplos de prueba
8. Guía de instalación
9. Instrucciones para la configuración
10. Ejemplos de configuración y monitoreo
11. Documento de diseño del proyecto

---

## 2. Descripción detallada de los protocolos y aplicaciones desarrolladas (Tony y Mats)

<!-- Tony coordina 2.1 y 2.2; Mats coordina 2.3 a 2.7. -->

### 2.1. Aplicaciones entregadas (Santi)

<!--
Qué se entrega y para qué sirve cada cosa: bin/socks5d (proxy + servidor de administración en el
mismo proceso) y bin/client (cliente de administración). Una figura simple: cliente SOCKS → proxy →
origen, y administrador → cliente → puerto de administración.
-->

#### 2.1.1. Línea de comandos del servidor (Santi)

<!--
Opciones -l -L -p -P -u -N -h -v, valores por defecto y por qué "::" escucha IPv4 e IPv6
(decisiones.md, decisión 9). Seguir las convenciones POSIX (enunciado §2.4).
-->

### 2.2. Proxy SOCKSv5 (Tony)

<!-- Explicar el protocolo tal como lo implementamos, no copiar el RFC. -->

#### 2.2.1. Saludo y negociación del método (Tony)

<!--
RFC 1928 §3. Métodos soportados: 0x02 obligatorio y 0x00 configurable en caliente; si el cliente
ofrece ambos se elige 0x02. GSSAPI no (0xFF). decisiones.md §2, decisión 3.
-->

#### 2.2.2. Autenticación usuario/contraseña (Tony)

<!-- RFC 1929: formato del mensaje, respuesta, qué pasa con credenciales inválidas. -->

#### 2.2.3. Pedido CONNECT y tipos de dirección (Tony)

<!-- ATYP IPv4, IPv6 y FQDN. BIND y UDP ASSOCIATE responden 0x07. -->

#### 2.2.4. Resolución de nombres sin bloquear (Tony)

<!--
Pool de 32 hilos para getaddrinfo, aviso al selector, retención del fd mientras resuelve y por qué
(decisiones.md, decisión 5; contratos.md §5).
-->

#### 2.2.5. Conexión al origen con reintentos (Tony)

<!-- Varias IPs en orden, 5 s por intento y 20 s en total (decisión 13). connect no bloqueante. -->

#### 2.2.6. Códigos de respuesta (Tony)

<!--
Tabla errno → REP y la comparación con microsocks, Tor y go-socks5 (decisión 14). BND.ADDR y
BND.PORT. Cierre dentro de los 10 s del RFC (estado LINGER, decisión 22).
-->

#### 2.2.7. Destinos prohibidos (Tony)

<!-- No permitir llegar al puerto de administración a través del proxy (decisión 15). -->

#### 2.2.8. Túnel: copia, backpressure y cierre parcial (Santi)

<!--
Estado COPY: buffers por sentido, dejar de leer cuando el otro lado no consume, shutdown(SHUT_WR)
al recibir EOF (decisiones.md §3).
-->

### 2.3. Protocolo de administración SOCKS5-ADMIN (Mats)

Protocolo propio para monitorear y configurar el servidor sin reiniciarlo; la especificación completa
está en el Anexo A. Corre sobre TCP (confiable, sin tener que reordenar ni retransmitir) en
`127.0.0.1:8080` por defecto. Es de texto: un comando por línea, ASCII, terminada en CRLF y de hasta
1024 bytes. Se eligió texto sobre binario porque se depura y se usa a mano con `nc` (decisión 1).

El servidor saluda con `+OK SOCKS5-ADMIN 1` (versión del protocolo). Cada comando recibe una respuesta,
en orden: `+OK [texto]` o `-ERR CÓDIGO [texto]`, donde el código es para programas y el texto para
personas. Las listas terminan en una línea con `.`, con *dot-stuffing* como POP3. Se aceptan varios
comandos sin esperar respuesta (*pipelining*).

| Comando | Qué hace |
|---------|----------|
| `AUTH <usuario> <clave>` | Autentica al administrador (único permitido, junto con `HELP` y `QUIT`, antes de autenticarse) |
| `METRICS` | Lista las métricas |
| `USERS`, `ADDUSER`, `DELUSER`, `PASSWD` | Lista, agrega, borra y cambia la clave de usuarios del proxy |
| `CONFIG`, `SET <opción> <valor>` | Muestra y cambia la configuración |
| `HELP`, `QUIT` | Ayuda y fin de la sesión |

Los errores tienen códigos fijos (`SYNTAX`, `UNKNOWN_COMMAND`, `AUTH_FAILED`, `USER_EXISTS`,
`OUT_OF_RANGE`, `BUSY`, `TIMEOUT`, entre otros). Límites: 16 sesiones, 30 s para autenticarse, 10 min de
inactividad y 3 intentos de `AUTH`. Las credenciales del administrador se leen de las variables de
entorno `SOCKS5_ADMIN_USER` y `SOCKS5_ADMIN_PASS`, no de la línea de comandos, donde se verían en `ps`
(decisión 2). No hay cifrado: por eso escucha en loopback y el proxy no deja conectarse a ese puerto
(decisión 15).

### 2.4. Servidor de administración (Mats)

Corre en el mismo selector que el proxy, sin bloquear. `mng.c` hace la E/S de las sesiones y
`mng_cmd.c` interpreta cada línea sin tocar sockets, igual que `conn.c` y los parsers; así el protocolo
se prueba sin red.

Cada sesión atiende un comando por vez: mientras tiene una respuesta pendiente solo escribe, así un
cliente que no lee no hace crecer la memoria del servidor. Al vaciarse la salida procesa las líneas que
quedaron en el buffer antes de volver a leer. Tolera comandos partidos en varias lecturas y respuestas
enviadas en varias escrituras; una línea de más de 1024 bytes se descarta y se responde
`-ERR LINE_TOO_LONG`. Con 16 sesiones abiertas, la siguiente recibe `-ERR BUSY`.

### 2.5. Cliente de administración (Mats)

`bin/client [-L dirección] [-P puerto]` usa las mismas opciones y variables de entorno que el servidor.
Se autentica solo y después atiende la entrada estándar y el socket con `poll()`: cada línea es un
comando, y de las listas muestra solo los datos. El prompt aparece solo en una terminal, así también
sirve para automatizar (`./client < comandos.txt`, decisión 8). Código de salida: 0 si todo salió bien,
1 si algún comando dio `-ERR` con la entrada redirigida, y 2 si no se pudo conectar o autenticar.

### 2.6. Usuarios (Mats)

Se guardan en memoria; se cargan con `-u` y se cambian en caliente. Nombre y clave tienen de 1 a 255
bytes imprimibles, sin espacios ni `:` (decisión 18). Se comparan por largo, porque llegan de la red y
pueden contener un byte cero, y la clave sin cortar en el primer byte distinto. Borrar un usuario no
corta sus conexiones abiertas: cada una guarda una copia del nombre (decisión 7).

### 2.7. Métricas (Mats)

Son volátiles (decisión 16):

| Métrica | Definición |
|---------|------------|
| `conns_total` / `conns_current` / `conns_peak` | Conexiones históricas, concurrentes y pico |
| `tunnels_total` / `tunnels_current` | Túneles establecidos y abiertos |
| `bytes_c2o` / `bytes_o2c` | Bytes transferidos en los túneles, por sentido |
| `auth_failed` | Autenticaciones SOCKS fallidas |
| `replies_00` … `replies_08` | Respuestas SOCKS por código: fallos de conexión, DNS, destinos prohibidos |
| `log_lost`, `uptime_ms` | Líneas de registro perdidas y tiempo desde el arranque |

Cada contador se actualiza desde un único lugar del código (contratos.md §8). Así no se cuenta dos veces
un evento y se cumplen invariantes verificables: sin clientes, `conns_current` vale 0.

### 2.8. Registro de acceso (Mats)

Responde la pregunta del enunciado (§1.8): quién se conectó a un sitio y cuándo. `access.log` tiene una
línea por evento (`AUTH_FAIL`, `REJECT`, `CONNECT`, `CLOSE`) con columnas separadas por TAB: fecha UTC,
evento, id de conexión, usuario, origen, destino pedido, IP de destino, código de respuesta y, al
cerrar, bytes y duración (contratos.md §8). El puerto de origen permite distinguir clientes detrás de
un NAT.

<!-- Ejemplo ilustrativo: reemplazar por líneas reales cuando el handshake (Tony) esté terminado. -->

```text
2026-11-30T21:15:04.123Z	CONNECT	412	juan	200.1.2.3:53882	example.org:443	[2001:db8::1]:443	00	-	-	-
2026-11-30T21:15:19.357Z	CLOSE	412	juan	200.1.2.3:53882	example.org:443	[2001:db8::1]:443	00	517	20481	15234
```

Usuario y destino se escapan como `\xHH` para que no se puedan inventar líneas. Las líneas se acumulan
en un buffer de 1 MiB que se vuelca una vez por vuelta del loop; si el disco falla, se cuentan en
`log_lost` (decisión 17).

### 2.9. [Segunda entrega] Captura de credenciales POP3 (Tony, Santi y Mats)

#### 2.9.1. Detección y enganche en el túnel (Santi)

<!-- Activación por puerto 110, enganche en copy.c (decisión 19). -->

#### 2.9.2. Análisis de USER/PASS y respuestas (Tony)

<!-- Parser que tolera comandos partidos en varias lecturas; +OK / -ERR. -->

#### 2.9.3. Registro de credenciales y activación (Mats)

Las credenciales capturadas van a `credentials.log`, con el mismo mecanismo y escapado que
`access.log` y permisos `0600`, porque contiene contraseñas. Cada línea tiene fecha, id de conexión,
usuario del proxy, origen, destino, protocolo, usuario y clave capturados, y si el servidor los aceptó.
Se desactiva con `-N` o en caliente con `SET dissectors_enabled false`.

<!-- Agregar un ejemplo real cuando el disector (Tony) esté terminado. -->

---

## 3. Problemas encontrados durante el diseño y la implementación (Tony, con aportes de todos)

<!--
Para cada problema: qué pasó, cómo se detectó y cómo se resolvió. Buen material:
contratos.md §1 (lo que encontró el prototipo) y decisiones.md §7 (bugs del código provisto).
-->

### 3.1. Código provisto por la cátedra (Santi)

<!--
selector.c: deadlock con el mutex, selector_thread y TSan, conf global, F_GETFD/F_GETFL; stm sin
evento de plazo; stm.h definía una variable global (fallaba al enlazar con GCC ≥ 10).
-->

### 3.2. Núcleo de E/S y concurrencia (Santi)

<!-- Límite de select, cambio a epoll, eventos viejos, límite de descriptores, cierre ordenado. -->

### 3.3. Protocolo SOCKS (Tony)

<!-- Bytes sobrantes entre mensajes, retención del fd durante el DNS, RST al cerrar con datos sin leer. -->

### 3.4. Administración, métricas y registro (Mats)

- **Memoria con clientes que no leen.** Interpretar todos los comandos al llegar acumulaba respuestas
  sin límite; se pasó a atender un comando por vez.
- **Comandos sin responder.** Las líneas que llegaban juntas quedaban en el buffer sin generar otro
  evento; ahora se procesan al terminar de enviar cada respuesta.
- **Cliente que cierra su escritura** (`printf ... | nc`): se descartaban sus comandos; ahora se
  responden antes de cerrar.
- **Errores hallados en una segunda revisión:** el aviso de plazo podía quedar en medio de una respuesta,
  y el cliente enviaba comandos después de `QUIT`. Se corrigieron y se agregaron a las pruebas.

---

## 4. Limitaciones de la aplicación (los tres)

<!-- Cada uno las de su área. Una oración por limitación: qué no hace y por qué se aceptó. -->

### 4.1. Núcleo de E/S (Santi)

<!-- Solo Linux (epoll); máximo de clientes según descriptores (decisión 20); plazos con 1 s de resolución. -->

### 4.2. Protocolo SOCKS (Tony)

<!-- Sin GSSAPI, BIND ni UDP ASSOCIATE; 32 consultas DNS lentas demoran otros FQDN. -->

### 4.3. Administración, métricas y registro (Mats)

- La administración no tiene cifrado; para acceso remoto, un túnel SSH.
- Usuarios y métricas solo en memoria: se pierden al reiniciar.
- Los registros crecen sin rotación, y si el disco se llena en medio de una línea, queda cortada.

### 4.4. Captura de credenciales (Tony y Mats)

<!-- Tony: solo puerto 110; no ve STLS ni POP3S (cifrados). -->

- Las contraseñas capturadas quedan en texto plano, protegidas solo por los permisos del archivo.

---

## 5. Posibles extensiones (los tres)

### 5.1. Núcleo de E/S (Santi)

<!-- Ej.: varios hilos de selector, ajustes de rendimiento según las pruebas de carga. -->

### 5.2. Protocolo SOCKS (Tony)

<!-- Ej.: BIND, UDP ASSOCIATE, GSSAPI, resolución asíncrona sin hilos. -->

### 5.3. Administración, métricas y registro (Mats)

TLS en la administración, persistencia de usuarios con contraseñas hasheadas, métricas por usuario,
comandos para ver y cortar conexiones activas, y rotación de registros.

### 5.4. Captura de credenciales (Tony y Mats)

<!-- Tony: más protocolos (FTP, HTTP Basic, IMAP), detección por contenido. -->

- Un comando de administración para consultar las credenciales capturadas.

---

## 6. Conclusiones (los tres)

<!--
Una conclusión general acordada entre los tres, más un párrafo de cada uno sobre lo aprendido en su
área. Incluir la conclusión de las pruebas de carga con su evidencia (pruebas-de-carga.md §7).
-->

### 6.1. Conclusión general (los tres)

### 6.2. Núcleo de E/S (Santi)

### 6.3. Protocolo SOCKS (Tony)

### 6.4. Administración, métricas y registro (Mats)

---

## 7. Ejemplos de prueba (Tony y Santi)

### 7.1. Tests unitarios (los tres, cada uno los de sus módulos)

<!-- Cómo correrlos (make test, make SAN=1) y qué cubre cada suite. -->

- Librerías de la cátedra (Santi)
- Parsers y handshake (Tony)
- Administración, métricas y registro (Mats): 5 suites (`users`, `metrics`, `access_log`,
  `credentials_log`, `mng_cmd`) con 40 casos: credenciales con un byte cero, columnas y escapado
  de los registros, fallos del disco, cada comando y código de error del protocolo.

### 7.2. Pruebas funcionales del proxy (Tony)

<!--
curl --socks5 y --socks5-hostname con IPv4, IPv6 y FQDN; nc; cada código de error; destino caído,
nombre inexistente, credenciales inválidas, envío de a 1 byte, cierre parcial. Comando + salida.
-->

### 7.3. Pruebas de la administración (Mats)

`test/integration/mng_test.sh` levanta el servidor y lo maneja con el cliente: usuarios, métricas,
`CONFIG`/`SET`, conteo de conexiones al proxy, códigos de salida, credenciales inválidas y `BUSY`. Pasan
sus 25 casos, también con ASan y UBSan. Ejemplo de *pipelining* con `nc`:

```text
$ printf 'AUTH admin s3cr3t\r\nUSERS\r\nFOO\r\nQUIT\r\n' | nc -q 2 127.0.0.1 8080
+OK SOCKS5-ADMIN 1
+OK autenticado
+OK 1 usuarios
juan
.
-ERR UNKNOWN_COMMAND comando desconocido
+OK chau
```

### 7.4. Pruebas de carga (Santi, con análisis de los tres)

<!--
Responde las preguntas del enunciado (§2.3): máxima cantidad de conexiones simultáneas y cómo se
degrada el throughput. Seguir pruebas-de-carga.md:
- entorno (namespaces, CPU, kernel, ulimit, flags de compilación);
- por escenario: curvas con y sin proxy, p99, errores, CPU del proxy;
- contraste con METRICS (test/stress/README.md);
- conclusión con evidencia: "el límite fue X porque…".
Los planes de JMeter los escribió Mats; los scripts de los escenarios 5 y 6, Tony.
-->

#### 7.4.1. Escenario 1: máximo de conexiones simultáneas (Santi)

#### 7.4.2. Escenario 2: túneles nuevos por segundo (Santi)

#### 7.4.3. Escenario 3: degradación del throughput (Santi)

#### 7.4.4. Escenario 4: justicia (Santi)

#### 7.4.5. Escenarios 5 y 6: backpressure y DNS lento (Tony)

#### 7.4.6. Escenario 7: fugas en una hora (Santi)

---

## 8. Guía de instalación detallada y precisa (Santi)

<!--
Paso a paso desde un clon limpio: dependencias (build-essential, pkg-config, check), make, dónde
quedan los binarios (bin/), make test. Aclarar que no compila nativo en Windows (usar WSL).
-->

---

## 9. Instrucciones para la configuración (Mats)

**Al arrancar.** Las opciones de línea de comandos están en la sección 2.1.1. Las credenciales del
administrador son obligatorias y se pasan por entorno, al servidor y al cliente:

```sh
export SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=s3cr3t
./bin/socks5d -u juan:clave
```

El servidor escribe `access.log` y `credentials.log` en el directorio actual.

**En caliente.** Con el cliente, `CONFIG` muestra las opciones y `SET <opción> <valor>` las cambia; si
falla, no cambia nada. Los usuarios se manejan con `ADDUSER`, `DELUSER` y `PASSWD`.

| Opción | Valores | Por defecto |
|--------|---------|-------------|
| `handshake_timeout_ms` | 1000 – 300000 | 10000 |
| `dns_timeout_ms`, `connect_attempt_timeout_ms` | 1000 – 60000 | 10000, 5000 |
| `connect_total_timeout_ms` | 1000 – 300000 | 20000 |
| `idle_timeout_ms` | 1000 – 86400000 | 300000 |
| `buffer_size` | 1024 – 1048576 | 16384 |
| `max_clients` | 1 – máximo calculado al arrancar | 5056 |
| `allow_no_auth`, `dissectors_enabled` | `true` / `false` | `false`, `true` |

Los plazos se aplican al próximo estado de cada conexión; `buffer_size` y `dissectors_enabled`, a las
conexiones nuevas; el resto, en el acto.

---

## 10. Ejemplos de configuración y monitoreo (Mats)

```text
$ printf 'ADDUSER ana clave123\nUSERS\nSET idle_timeout_ms 60000\nSET buffer_size 12\n' | ./bin/client
+OK usuario agregado
+OK 2 usuarios
juan
ana
+OK
-ERR OUT_OF_RANGE fuera de los limites permitidos
+OK chau

$ printf 'METRICS\n' | ./bin/client | grep conns
conns_total 2
conns_current 0
conns_peak 1
```

<!-- Reemplazar METRICS por una corrida con túneles cuando el handshake (Tony) esté terminado. -->

Para buscar en el registro quién se conectó a un sitio:

```sh
awk -F'\t' '$2 == "CONNECT" && $6 ~ /^example\.org:/ { print $1, $4, $5 }' access.log
```

---

## 11. Documento de diseño del proyecto (Santi)

<!-- Basado en contratos.md. Diagramas: capas, estados de una conexión, vida de una conexión. -->

### 11.1. Arquitectura y capas (Santi)

<!-- lib / shared / server / client y cómo el Makefile impide dependencias indebidas (contratos.md §2). -->

### 11.2. Módulos y responsabilidades (Santi)

<!-- Quién hace qué en una conexión (contratos.md §3). -->

### 11.3. Máquina de estados de una conexión (Santi y Tony)

<!-- Tabla de estados, intereses y plazos; bytes sobrantes (contratos.md §4). -->

### 11.4. Multiplexado, memoria e hilos (Santi)

<!-- selector/epoll (§10), vida de una conexión y references (§5), memoria (§6), hilos (§7). -->

### 11.5. Arranque y cierre (Santi)

<!-- Orden y por qué (contratos.md §9); señales (decisión 12). -->

### 11.6. Administración, métricas y registro (Mats)

```text
mng.c (sesiones y E/S) ──► mng_cmd.c (intérprete) ──► users, metrics, config
client/ ──► shared/mng_proto.h ◄── mng_cmd.c
access_log.c, credentials_log.c ──► log_buffer.c
```

`mng_proto.h` es el único header común a servidor y cliente, así no pueden desincronizarse. Ninguno de
estos módulos depende de `conn.h`, todos se usan solo desde el hilo principal (sin locks), y cada uno
tiene su suite de tests.

---

## Anexo A. Especificación del protocolo de administración (Mats)

Ver `docs/protocolo-mng.txt` en el repositorio.

<!-- Al generar el PDF, pegar acá el contenido de docs/protocolo-mng.txt. -->

## Anexo B. Código de terceros (Mats)

Código provisto por la cátedra, incorporado con su autoría original en el historial de git:
`src/lib/` (`buffer`, `netutils`, `parser`, `parser_utils`, `selector`, `stm`, de Juan F. Codagnone, con
modificaciones del grupo), `src/server/args.{c,h}` y el ejemplo de `catedra/ejemplo/`. Los tests usan la
librería check (LGPL 2.1).
