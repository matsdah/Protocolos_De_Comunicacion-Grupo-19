# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Proyecto

TP Especial de Protocolos de Comunicación (ITBA, 2026/2): EstoiSocks (binario `socks5d`), proxy SOCKSv5 (RFC 1928 + auth RFC 1929)
en **C11**, con E/S no bloqueante multiplexada, un protocolo de administración propio y su cliente.
Todo el repo (código, comentarios, docs, commits) está en español.

Antes de tocar código, leer:
- `docs/contratos.md`: **contratos entre módulos** (quién hace qué, estados, memoria, hilos, reglas). Si
  el código y este documento no coinciden se corrigen en el mismo PR.
- `docs/decisiones.md`: decisiones de diseño cerradas y por qué (con lo descartado).
- `docs/division-trabajo.md`: dueño de cada archivo (Santi = E/S, Tony = SOCKS, Mats = administración).
- `docs/protocolo-mng.txt`: especificación del protocolo de administración (SOCKS5-ADMIN). Si cambia el
  comportamiento de `mng`/`mng_cmd` o del cliente, se actualiza en el mismo commit.
- `docs/enunciado-2026-2-r0.txt`: enunciado. `TODO.md`: avance. El informe se redacta en un Google Doc
  aparte, fuera del repositorio.

## Comandos

Solo compila en Linux/WSL (POSIX, pthreads). Desde Windows, anteponer `wsl` o usar
`wsl -e sh -c 'cd /mnt/c/... && make ...'`.

```sh
make                 # bin/socks5d (servidor) y bin/client
make test            # compila y corre todos los tests de test/unit/ (requiere libcheck + pkg-config)
make bin/stm_test && ./bin/stm_test          # un solo test
CK_RUN_CASE="<caso>" ./bin/selector_test     # un solo caso de check
make SAN=1           # ASan + UBSan (hacer `make clean` antes; lo mismo al cambiar CFLAGS)
make check-headers   # cada header debe compilar solo
make stubs           # lista los STUB(dueño) pendientes
make clean
test/integration/mng_test.sh                  # servidor + cliente de administración (después de make)
test/integration/mng_addr_test.sh             # -L en un comodín no arranca (R-11)
test/integration/socks_test.sh                # SOCKS de punta a punta y 500 clientes (python3; curl opcional)
```

Para ejecutar: el servidor **no arranca** sin `SOCKS5_ADMIN_USER` y `SOCKS5_ADMIN_PASS` en el entorno
(credenciales del administrador; el cliente lee las mismas). Escribe `access.log` y `credentials.log` en
el directorio actual: al probar a mano, correrlo desde un directorio temporal.

```sh
SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=secreto ./bin/socks5d -u juan:clave -P 9090
printf 'METRICS\nUSERS\n' | SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=secreto ./bin/client -P 9090
```

Pruebas de carga con JMeter: `test/stress/jmeter.sh` (sin root; cómo usarlo en
`test/stress/README.md`). Resultados y conclusiones en `docs/pruebas-de-carga.md` §8. Al medir, el
proxy no debe escribir sus registros en `/mnt/*` desde WSL: el disco de Windows lo traba (R-61).

`CFLAGS` es libre (`make CFLAGS=-O2`); los flags obligatorios (`-std=c11 -Wall -Wextra -pedantic
-pthread -D_POSIX_C_SOURCE=200809L`) se agregan siempre. El Makefile descubre los `.c` solos: agregar un
archivo no requiere tocarlo. Los tests son `test/unit/*_test.c` y se enlazan contra `obj/libserver.a` +
`obj/libprotos.a` (algunos incluyen el `.c` que prueban para llegar a funciones `static`).

## Arquitectura

Capas, forzadas por los `-I` que el Makefile da a cada carpeta (una dependencia indebida no compila).
Cada capa tiene `include/` (los `.h`) y `src/` (los `.c`); los objetos van a `obj/<capa>/`:

```text
src/client ─► src/shared ─► src/lib
src/server ─► src/shared ─► src/lib
```

- `src/lib/`: librerías de la cátedra (Codagnone): `selector` (multiplexor + notificación de trabajos
  bloqueantes por señal), `stm` (máquina de estados), `buffer`, `parser`, `netutils`. El grupo las
  modificó (`selector.c`, `stm` con `on_timeout`, un cast en `parser.c`, un valor por defecto en
  `parser_utils.c`, includes); ver `contratos.md`
  §10. `selector.h` no cambia aunque el interior use `epoll`.
- `src/shared/include/mng_proto.h`: único header común a servidor y cliente (constantes del protocolo de
  administración: texto por líneas `\r\n`, `+OK` / `-ERR`, listas terminadas en `.`).
- `src/server/`: un hilo principal con el selector + un pool de hilos para `getaddrinfo` (`resolver`).
  - `conn.c` es el **único** dueño de `accept`, de registrar/cerrar fds, del `recv`/`send` del
    handshake y de los intereses del selector (salvo en `COPY`, que es de `copy.c`).
  - `hello`, `auth`, `request`, `reply` solo interpretan/arman buffers (retornan `enum parse_status`) y
    **no incluyen `conn.h`**, igual que `users`, `metrics`, `access_log`, `config`, `addr`, `clock`:
    así se prueban sin sockets.
  - `handshake.c` y `connect.c` deciden el estado siguiente; `connect.c` hace el `connect` no
    bloqueante con reintentos entre IPs y entrega el fd a `conn.c`.
  - Estados: `HELLO_READ/WRITE → AUTH_READ/WRITE → REQUEST_READ → RESOLVING → CONNECTING →
    REPLY_WRITE → COPY`, más `LINGER` (cerrar escritura y descartar tras un error) y `DONE`/`ERROR`.
    Tabla de intereses y plazos en `contratos.md` §4.
  - Orden de arranque y cierre en `main.c`, documentado en `contratos.md` §9: no reordenar.
  - Cada métrica y cada línea de `access.log` tiene **un solo lugar de llamada** (`contratos.md` §8).
  - Administración, con el mismo reparto que `conn`/parsers: `mng.c` hace toda la E/S de las sesiones
    (en el mismo selector, una respuesta pendiente por vez: mientras hay salida no lee) y `mng_cmd.c`
    interpreta líneas y arma respuestas sin sockets, así se prueba con `check`. Las respuestas del
    protocolo son ASCII (sin tildes): no usar `users_strerror()` en ellas.
  - `access_log` y `credentials_log` escriben con `log_buffer` (buffer de 1 MiB volcado una vez por vuelta
    del loop en `main.c`; los fallos de disco se cuentan con `metrics_log_lost`, nunca se reportan a quien
    llama). Todo texto que venga de la red se escapa con `log_buffer_escape`.
- `src/client/`: cliente de administración (`poll()` sobre stdin y socket). Puede bloquear: la regla de
  E/S no bloqueante es del servidor. Salida 0 / 1 (hubo `-ERR` con la entrada redirigida) / 2 (sin sesión).
- `catedra/ejemplo/`: ejemplo original de la cátedra, solo referencia; no se compila.

Los módulos pendientes tienen la macro `STUB(dueño)` y compilan con comportamiento mínimo. Solo queda
`dissector` (POP3, segunda entrega: no aplica, el grupo va a la primera fecha).

## Reglas que no son obvias

- Nada bloqueante en el hilo principal: ni `getaddrinfo`, ni `sleep`, ni `sock_blocking_*` de
  `netutils`. E/S no bloqueante y lecturas/escrituras parciales correctas son condición de aprobación.
- `EAGAIN`/`EWOULDBLOCK`/`EINTR` nunca son errores. Tras cambiar a un estado de lectura, si el buffer
  cliente→origen tiene bytes se vuelve a llamar al handler (TCP no conserva límites de mensaje).
- `send` siempre con `MSG_NOSIGNAL`. Datos de red se tratan por largo, no como strings con `\0`.
- Tras desregistrar `client_fd` no se toca más el `struct conn`. Mientras hay una consulta DNS en
  vuelo el fd del cliente se retiene (shutdown, no close) porque el aviso viaja por número de fd.
- `users`, `metrics`, `access_log` y `config` no tienen locks: solo desde el hilo principal.
- Estilo de código (formato, funciones, encabezados de archivo, includes, comentarios y tests) en
  `contratos.md` §12, "Estilo": firma de función en una línea y llave pegada (`if(x){`, `}else{`).
  El código de la cátedra (`src/lib`, `args.c`/`args.h` y sus pruebas) conserva su formato.
- Todo símbolo fuera de un header es `static`; los públicos llevan el prefijo del módulo. Ningún header
  puede llamarse como uno del sistema.
- Plazos con `clock_now_ms()`; fechas de registros con `CLOCK_REALTIME`.
- Cambiar una firma, un estado o el orden de arranque requiere PR aparte con el OK de los tres y
  actualizar `contratos.md`. Agregar métricas/opciones/funciones no.
- No reescribir la historia de git: se entrega el repo con su historia, y los commits los firma quien
  escribió el código. Código de terceros solo si lo publicó la cátedra en esta cursada (con atribución)
  o fue aprobado en el foro.
