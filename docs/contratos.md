# Contratos entre módulos

Qué puede esperar cada módulo de los demás, y por qué. La firma exacta está en cada header; acá está
lo que no entra en una firma. Si el código y este documento no coinciden, es un error de uno de los
dos: se corrige en el mismo PR.

- Qué se decidió: [decisiones.md](decisiones.md).
- Quién hace qué: [division-trabajo.md](division-trabajo.md).

## 1. Cómo se validó

Antes de fijar los headers se escribió sobre ellos un prototipo descartable del proxy completo (no
está en el repo). Pasó, con ASan, UBSan y ThreadSanitizer, 25 pruebas: IPv4, IPv6 y FQDN; mensajes
de a 1 byte; todo el handshake en un segmento con FIN; cierre parcial; 5 MB con backpressure; 400
túneles simultáneos; cada código de error; destinos prohibidos; plazos de handshake y DNS; clientes
que se van durante el DNS; SIGTERM con consultas en vuelo. Aparte se probaron el plazo de conexión y
los reintentos entre varias IPs.

Lo que encontró ya está incorporado:

| Problema | Solución |
|----------|----------|
| `selector.c` llamaba a los handlers con un mutex tomado: con un pool de hilos, deadlock (reproducido) | Se desprende la lista antes |
| `stm` no tiene evento de plazo | Se agregó `on_timeout` |
| `selector_thread` se escribía en cada vuelta mientras otros hilos la leían (TSan) | Se fija al crear el selector |
| `CONNECT` sin su `CLOSE` si el cliente se iba durante el DNS | Campo `connected` |
| Fugas al salir si no se esperaba a los hilos ociosos | `resolver_destroy()` hace `join` |
| `limits.h` tapaba al `<limits.h>` del sistema | Se llama `fd_limits.h` |
| `buffer.h` y `selector.h` no compilaban solos | Se agregaron sus `#include` |

Después se pasó a `epoll` (§10) y se repitieron todas las pruebas.

## 2. Capas

```text
client ──► shared ──► lib
server ──► shared ──► lib
```

El Makefile solo da a cada capa los `-I` que puede usar: `lib` no puede incluir nada de `server`, y
el cliente no puede incluir nada del servidor. Así una dependencia indebida no compila.

Dentro de `server`:

```text
main ─► todos
conn ─► handshake, connect, copy, resolver, users*, metrics, access_log, config
handshake ─► hello, auth, request, reply, resolver, connect, users, metrics, access_log, config
connect ─► conn, policy, reply, config            copy ─► conn, dissector, metrics, config
mng ─► mng_cmd, config            mng_cmd ─► users, metrics, config
access_log, credentials_log ─► log_buffer, addr            log_buffer ─► metrics
```

`mng_cmd` interpreta el protocolo de administración sin tocar sockets; toda la E/S de las sesiones está
en `mng.c`. Es el mismo reparto que entre `conn.c` y los parsers del handshake.

`hello`, `auth`, `request`, `reply`, `users`, `metrics`, `access_log`, `config`, `addr` y `clock` **no
incluyen `conn.h`**. Es lo que permite probarlos sin sockets. (*) `conn` no llama a `users`: usa la
copia del nombre.

## 3. Quién hace qué en una conexión

| Responsabilidad | Único responsable |
|-----------------|-------------------|
| `accept`, crear y liberar `struct conn` | `conn.c` |
| Registrar y cerrar descriptores | `conn.c` |
| `recv` y `send` del handshake | `conn.c` |
| Intereses en el selector | `conn.c` (en `CONN_COPY`, `copy.c`) |
| Interpretar mensajes SOCKS | `hello.c`, `auth.c`, `request.c`: solo buffers |
| Decidir qué estado sigue | `handshake.c`, `connect.c` |
| `socket` y `connect` al origen | `connect.c`, que entrega el fd a `conn.c` |
| `recv` y `send` del túnel | `copy.c` |

**Por qué toda la E/S del handshake en un solo lugar.** Las lecturas y escrituras parciales y la E/S
no bloqueante son condición de aprobación (§3 del enunciado). Con un solo `recv` y un solo `send`
para todo el handshake se revisan una vez. Además los parsers se prueban sin red.

## 4. Estados

| Estado | Interés cliente / origen | Plazo | Siguiente |
|--------|--------------------------|-------|-----------|
| `HELLO_READ` | R / – | handshake | `HELLO_WRITE` |
| `HELLO_WRITE` | W / – | handshake | `AUTH_READ`, `REQUEST_READ` (0x00), `LINGER` (0xFF) |
| `AUTH_READ` | R / – | handshake | `AUTH_WRITE` |
| `AUTH_WRITE` | W / – | handshake | `REQUEST_READ`, `LINGER` |
| `REQUEST_READ` | R / – | handshake | `RESOLVING`, `CONNECTING`, `REPLY_WRITE` |
| `RESOLVING` | – / – | dns | `CONNECTING`, `REPLY_WRITE` |
| `CONNECTING` | – / W | intento | `CONNECTING` (otra IP), `REPLY_WRITE` |
| `REPLY_WRITE` | W / – | reply | `COPY`, `LINGER` |
| `COPY` | según buffers | inactividad | `DONE` |
| `LINGER` | R / – | linger | `DONE` |

Cualquiera puede pasar a `ERROR`. Con `DONE` o `ERROR`, `conn.c` cierra.

- **El plazo de handshake corre desde el `accept` y no se renueva.** Si se renovara con cada byte, un
  cliente que envía un byte cada 9 s ocuparía un lugar para siempre.
- **Los plazos son del estado.** `conn.c` fija los de `RESOLVING`, `REPLY_WRITE`, `LINGER` y `COPY` al
  entrar. El de `CONNECTING` lo fija `connect.c` por intento (el menor entre el intento y lo que
  queda del total). `copy.c` renueva el de inactividad con cada byte.
- **Al vencer** se llama a `stm_handler_timeout()`: `resolve_timeout()`, `connect_timeout()`, o pasa a
  `ERROR` en los demás. Todos los estados no terminales definen `on_timeout`.
- **`on_arrival` no puede fallar** ni elegir otro estado: `stm` no lo permite. Lo que puede fallar va
  en la función que retorna el estado. Por eso `connect_start()` se llama desde quien termina el
  estado anterior y no al llegar a `CONNECTING`.
- **`LINGER`** existe porque cerrar un socket con bytes sin leer manda RST, y el cliente puede perder
  la respuesta de error. Se cierra la escritura y se descarta lo que llegue. `REPLY_WRITE` + `LINGER`
  duran menos de 10 s, como exige el RFC 1928 (lo verifica un `_Static_assert` en `config.h`).
- **En `RESOLVING` y `CONNECTING` no se lee al cliente.** Si se va, se nota al responder. A cambio, no
  hay que guardar datos que todavía no se sabe si se van a poder enviar.

### Bytes que sobran

TCP no conserva límites: en un `recv` puede venir el final de un mensaje y el siguiente entero. Esos
bytes ya no generan otro evento, así que hay que procesarlos sin esperarlo. Regla para `conn.c`:

> Después de cada evento, si el estado cambió a uno de lectura y `buf[DIR_C2O]` tiene bytes, se vuelve
> a llamar a su handler de lectura, hasta que el estado deje de cambiar.

El handler de lectura del handshake tolera `EAGAIN` e igual procesa lo que haya en el buffer. Si llegó
el EOF y el mensaje sigue incompleto, pasa a `ERROR`. Si llegó con el mensaje completo se sigue: un
cliente puede enviar todo, cerrar su escritura y esperar la respuesta (`client_eof`).

Al entrar a `COPY`, `buf[DIR_C2O]` puede tener bytes para el origen: son parte del túnel.

## 5. Vida de una conexión

`references` cuenta los descriptores registrados en el selector. Cada `handle_close` resta uno; con
cero se libera la memoria. Después de desregistrar `client_fd` **no se toca más `c`**: lo que haga
falta se copia antes.

```text
conn_close(c):
    si c->connected: registrar ACCESS_CLOSE          si c->tunnel: metrics_tunnel_closed()
    conn_detach_origin(c)
    si c->dns_job != NULL y resolver_cancel() == false:
        closing = true; shutdown(client_fd); interés OP_NOOP      ← se retiene el fd
    si no:
        desregistrar client_fd y cerrarlo
```

Evento `block` en `conn.c`:

| Situación | Qué hacer |
|-----------|-----------|
| `closing` | `resolver_take()`, liberar la lista y terminar de cerrar |
| El estado ya no es `RESOLVING` (venció el plazo) | `resolver_take()` y liberar la lista |
| `RESOLVING` | `stm_handler_block()` → `resolve_done()` |

**Por qué retener el fd.** El aviso del DNS viaja por número de descriptor. Si se cerrara, el kernel
podría dárselo a otra conexión y el aviso llegaría a quien no corresponde.

**Es una sola función de cierre**, de Santi. Tony solo asigna `dns_job`.

### Eventos viejos

Un mismo `select`/`epoll_wait` puede informar un fd que otro handler acaba de cerrar y que ya fue
reasignado. Por eso:
- `EAGAIN`, `EWOULDBLOCK` y `EINTR` nunca son errores.
- `connect_ready()` confirma con `getpeername()`: un `connect()` en curso informa `SO_ERROR` 0.

## 6. Memoria

| Qué | Quién reserva | Quién libera |
|-----|---------------|--------------|
| `struct conn` y sus buffers | `conn.c`, al aceptar | `conn.c`, con `references` en 0 |
| Lista de `getaddrinfo` | resolver | Pasa a `connect_ctx`; la libera `connect_ctx_destroy()` |
| `resolver_job` | `resolver_submit` | `resolver_take`, `resolver_cancel` o `resolver_destroy` |
| `dissector` | `copy_init` | `conn.c`, al liberar |
| Nombre de usuario | Copia en `c->username` | – |

- Los buffers se reservan al aceptar: si falta memoria se sabe ahí y no a mitad de un túnel.
- `buffer_compact()` antes de cada `recv`: el buffer solo se compacta cuando queda vacío.
- `buf[DIR_O2C]` está vacío cuando se arma una respuesta, y `CONFIG_BUFFER_MIN` alcanza para
  cualquiera. Las funciones `*_marshall` retornan `false` si no entra: es un error de programación.

## 7. Hilos

Un hilo principal y los del resolver. **Todo se usa solo desde el principal**, salvo el resolver por
dentro. `users`, `metrics`, `access_log` y `config` no tienen locks, y los hilos del resolver no
pueden llamarlos.

- Los hilos del resolver bloquean todas las señales.
- Orden de locks: mutex del resolver → mutex del selector.
- `selector_select()` se llama desde el hilo que creó el selector.

## 8. Métricas y registro

Un solo lugar de llamada por función. Es lo que garantiza que los números cuadren.

| Función | La llama | Cuándo |
|---------|----------|--------|
| `metrics_conn_opened` | `conn.c` | Se creó la conexión |
| `metrics_conn_closed` | `conn.c` | Se liberó (después de un fd retenido, si lo hubo) |
| `metrics_tunnel_opened` | `copy.c` | `copy_init` |
| `metrics_tunnel_closed` | `conn.c` | `conn_close`, si hubo túnel |
| `metrics_bytes` | `copy.c` | `send` aceptó bytes |
| `metrics_auth_failed` | `handshake.c` | Credenciales inválidas |
| `metrics_reply` | `handshake.c` | Se armó una respuesta |
| `metrics_log_lost` | `access_log.c`, `credentials_log.c` | No se pudo escribir |
| `access_log_write(AUTH_FAIL)` | `handshake.c` | Credenciales inválidas |
| `access_log_write(CONNECT / REJECT)` | `handshake.c` | `handshake_succeed` / `handshake_fail` |
| `access_log_write(CLOSE)` | `conn.c` | `conn_close`, si `connected` |

Se debe cumplir siempre: `CONNECT` = `CLOSE` al terminar, y `conns_current` = 0 sin clientes. Es una
buena prueba automática.

### Formato de access.log

Una línea por evento, terminada en `\n`. Columnas separadas por un TAB, en este orden. Lo que no
corresponde es `-`.

| # | Columna | Ejemplo |
|---|---------|---------|
| 1 | Fecha UTC, ISO 8601 con milisegundos | `2026-11-30T21:15:04.123Z` |
| 2 | Evento: `AUTH_FAIL`, `REJECT`, `CONNECT`, `CLOSE` | `CLOSE` |
| 3 | Id de conexión | `412` |
| 4 | Usuario | `juan` |
| 5 | Origen | `200.1.2.3:53882` |
| 6 | Destino pedido: FQDN y puerto (`-` si pidió una IP) | `example.org:443` |
| 7 | Última IP de destino que se intentó | `[2001:db8::1]:443` |
| 8 | Código de respuesta en hexadecimal (`-` en `AUTH_FAIL`) | `00` |
| 9, 10 | Bytes cliente→origen y origen→cliente (solo `CLOSE`) | `517`, `20481` |
| 11 | Duración en ms (solo `CLOSE`) | `15234` |

Usuario y FQDN vienen de la red: todo byte fuera de `0x21`–`0x7E`, y la barra invertida, se escriben
`\xHH`. Si no, un nombre con un salto de línea permitiría falsificar el registro.

### Formato de credentials.log (segunda entrega)

Mismas reglas que `access.log` (TAB, `-`, escapado). El archivo queda con permisos `0600` aunque ya
existiera: contiene contraseñas.

| # | Columna | Ejemplo |
|---|---------|---------|
| 1 | Fecha UTC, ISO 8601 con milisegundos | `2026-11-30T21:15:04.123Z` |
| 2 | Id de conexión (une con `access.log`) | `412` |
| 3 | Usuario del proxy | `juan` |
| 4 | Origen | `200.1.2.3:53882` |
| 5 | Destino pedido: FQDN y puerto (`-` si pidió una IP) | `pop.example.org:110` |
| 6 | IP de destino | `192.168.1.10:110` |
| 7 | Protocolo | `POP3` |
| 8, 9 | Usuario y contraseña capturados | `alice`, `s3cr3t` |
| 10 | `OK` si el servidor aceptó la contraseña, `ERR` si no | `OK` |

Los dos registros se escriben con `log_buffer` (buffer de 1 MiB que se vuelca en cada vuelta).

## 9. Arranque y cierre

Está implementado en `main.c`. El orden importa:

| Arranque | Por qué ahí |
|----------|-------------|
| `parse_args`, señales | – |
| `fd_limits_init` → `config_init` | El máximo de clientes depende del límite |
| `metrics`, `users`, registros | Los usan todos |
| `listener_open` ×2, `policy_set_management` | La política necesita la dirección real |
| `selector_init`, `selector_new` | – |
| `resolver_init` | Después del selector: los hilos heredan su máscara de señales |
| `conn_init`, `mng_init` | Desde acá llegan clientes |

| Cierre | Por qué ahí |
|--------|-------------|
| `resolver_destroy` | Primero: después nadie más notifica al selector |
| `conn_stop_accepting`, `conn_destroy_all`, `mng_destroy` | Usan el selector |
| `selector_destroy` | – |
| Registros y usuarios | Al final: cerrar conexiones todavía escribe líneas |

En cada vuelta: `selector_select` → `conn_tick` → `mng_tick` → volcado de registros → ¿terminar?

## 10. Selector y epoll

`selector.h` **no cambia**. El interior usa `epoll`, por nivel como `select`, y conserva:
- `handle_read` ante error o cierre si hay interés de lectura, y `handle_write` si lo hay de
  escritura (como hace `select`). `EPOLLERR` y `EPOLLHUP` llegan aunque no se pidan.
- Con `OP_NOOP` no llega ningún evento: el fd sale de epoll.
- Un fd desregistrado durante una vuelta no recibe eventos de esa vuelta, ni el fd que reusa su
  número: cada registro lleva una generación en el evento.
- Los handlers corren sin el mutex tomado.
- La espera sigue desbloqueando solo la señal de notificación (`epoll_pwait`).

Cambios ya hechos a las librerías de la cátedra: `selector.c` (`epoll`, mutex, `selector_thread`, `conf`
estática), `stm` (`on_timeout`), `buffer.h` y `selector.h` (`#include`). `conf` es `static` porque
como global chocaría al enlazar con cualquier otra variable `conf`.

## 11. Stubs

Cada `.c` pendiente tiene una marca `STUB(dueño)`. `make stubs` las lista.

| Stub | Qué hace | Para quién sirve |
|------|----------|------------------|
| `config` | Valores por defecto; `config_set` no conoce opciones | Tony, Mats |
| `fd_limits` | 500 clientes | Santi |
| `conn` | Acepta y cierra | – |
| `resolver` | Rechaza todo | Santi |
| `policy` | Permite todo | Tony |
| `copy`, `handshake`, `connect` y parsers | Fallan o terminan en el acto | – |
| `dissector` | Nunca analiza | Santi |

Ya implementados, porque sin ellos nadie puede ejecutar nada: `main`, `listener`, `addr`, `clock`.
Revisarlos: hay que poder defenderlos.

Implementados por Mats (rol C): `users`, `metrics`, `access_log`, `credentials_log`, `mng` y el cliente.
`CONFIG` y `SET` ya funcionan contra `config_foreach` y `config_set`: muestran y cambian opciones en
cuanto `config.c` tenga su tabla.

Cómo avanzar sin esperar:
- **Tony:** los parsers se prueban con un buffer. `handshake.c` se prueba con un `struct conn` armado
  a mano: no hace E/S.
- **Santi:** `conn.c` con un `handshake` provisorio que conecta a un destino fijo con
  `connect_ctx_set_literal()`; `copy.c` no depende de SOCKS.
- **Mats:** `mng` y el cliente hablan entre sí. `bin/socks5d` ya abre los dos puertos.

## 12. Reglas de código

- Los headers compilan solos (`make check-headers`).
- Nada bloqueante en el hilo principal: ni `getaddrinfo`, ni `sleep`, ni sockets bloqueantes, ni las
  funciones `sock_blocking_*` de `netutils`.
- `send` siempre con `MSG_NOSIGNAL`.
- Todo símbolo que no esté en un header es `static`. Los públicos llevan el prefijo del módulo.
- No poner a un header el nombre de uno del sistema: con `-I` lo taparía.
- Plazos con `clock_now_ms()`; fechas del registro con `CLOCK_REALTIME`.
- Lo que llega de la red se trata por largo, no como texto terminado en cero.

## 13. Cambiar un contrato

| Cambio | Qué requiere |
|--------|--------------|
| Agregar una métrica, opción de configuración o función | Nada más: está previsto |
| Agregar un campo a `struct conn` | Aviso al dueño de la sección |
| Cambiar una firma, un estado o el orden de arranque | PR aparte con el OK de los tres, que actualiza este documento |

Previsto para crecer sin romper: `metrics_snapshot` se entrega entero, `config` se maneja por nombre,
`access_info` es un struct, y el disector ya tiene su enganche.
