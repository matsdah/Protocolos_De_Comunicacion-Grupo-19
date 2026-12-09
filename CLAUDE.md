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
make clean
test/integration/mng_test.sh                  # servidor + bin/client (después de make)
test/integration/mng_proto_test.sh            # protocolo de administración con nc, sin bin/client
test/integration/mng_addr_test.sh             # -L en un comodín no arranca (R-11)
test/integration/socks_test.sh                # SOCKS de punta a punta y 500 clientes (python3; curl opcional)
test/integration/signals_test.sh              # cierre con SIGTERM/SIGINT y segunda señal
```

Para ejecutar: el servidor **no arranca** sin `SOCKS5_ADMIN_USER` y `SOCKS5_ADMIN_PASS` en el entorno
(credenciales del administrador; el cliente lee las mismas). Escribe `access.log` en el directorio
actual: al probar a mano, correrlo desde un directorio temporal.

```sh
SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=secreto ./bin/socks5d -u juan:clave -P 9090
SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=secreto ./bin/client -P 9090 metrics   # ./bin/client -h: subcomandos
```

Pruebas de carga con JMeter: `test/stress/jmeter.sh` (sin root; cómo usarlo en
`test/stress/README.md`). Resultados y conclusiones en `docs/pruebas-de-carga.md` §8 (JMeter) y §9 (escenarios 5 y 6). Al medir, el
proxy no debe escribir sus registros en `/mnt/*` desde WSL: el disco de Windows lo traba (R-61).

`CFLAGS` es libre y por defecto vale `-O2 -g`, el valor de la entrega (para depurar: `make clean &&
make CFLAGS="-g -O0"`). Los flags obligatorios (`-std=c11 -Wall -Wextra -pedantic -pthread
-D_POSIX_C_SOURCE=200809L`) se agregan siempre. `make` y `make test` deben compilar sin warnings:
con `-O2` aparecen algunos que con `-O0` no se ven (p. ej. `warn_unused_result`). El Makefile descubre los `.c` solos: agregar un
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
  - En `COPY` la escritura es optimista: `copy_read` intenta el `send` en el mismo evento y pide
    `OP_WRITE` solo si quedaron bytes; `copy.c` no repite `selector_set_interest` si el interés no
    cambió. No volver a esperar `EPOLLOUT` antes de cada `send` (lo marcó la devolución).
  - Cierre: la primera señal cierra los sockets pasivos (rechazo inmediato) y espera sin plazo a que
    terminen las conexiones y sesiones abiertas; la segunda corta (decisión 12, `signals_test.sh`).
  - Orden de arranque y cierre en `main.c`, documentado en `contratos.md` §9: no reordenar.
  - Cada métrica y cada línea de `access.log` tiene **un solo lugar de llamada** (`contratos.md` §8).
  - Administración, con el mismo reparto que `conn`/parsers: `mng.c` hace toda la E/S de las sesiones
    (en el mismo selector, una respuesta pendiente por vez: mientras hay salida no lee) y `mng_cmd.c`
    interpreta líneas y arma respuestas sin sockets, así se prueba con `check`. Las respuestas del
    protocolo son ASCII (sin tildes): no usar `users_strerror()` en ellas.
  - `access_log` escribe con `log_buffer` (buffer de 1 MiB volcado una vez por vuelta del loop en
    `main.c`; los fallos de disco se cuentan con `metrics_log_lost`, nunca se reportan a quien
    llama). Todo texto que venga de la red se escapa con `log_buffer_escape`.
- `src/client/`: cliente de administración, un subcomando por invocación (`add-user`, `del-user`,
  `passwd`, `users`, `metrics`, `config`, `set`; decisión 8). El usuario nunca escribe el protocolo:
  `client_args.c` valida los operandos, `main.c` arma la línea, lee la respuesta completa (las listas
  se juntan hasta el `.` y se imprimen recién entonces) y la muestra en castellano, y `mng_conn.c` hace
  la E/S con `poll()` y un plazo de 10 s para toda la sesión. Salida 0 (ok) / 1 (`-ERR` del comando) /
  2 (uso incorrecto) / 3 (sin sesión, plazo o respuesta mal formada).
- `catedra/ejemplo/`: ejemplo original de la cátedra, solo referencia; no se compila.

El grupo se presenta en la primera entrega: el disector de credenciales POP3 (punto 9 del enunciado,
solo para la segunda) no se implementa, y no hay que agregar código ni documentación para él.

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
  En todo el código, también el de la cátedra:
  - La definición de una función no se parte entre el tipo de retorno y el nombre (`int main(void) {`,
    no `int` y `main(void) {` en dos líneas).
  - Nada se alinea en columnas: un solo espacio entre tokens (`static bool mng_set;`, no
    `static bool          mng_set;`), también en campos de `struct`, prototipos, `#define`,
    inicializadores, asignaciones y comentarios al final de la línea.
  - Los `#include` van en un solo bloque, sin líneas en blanco entre ellos.

  Fuera de eso, el código de la cátedra (`src/lib`, `args.c`/`args.h` y sus pruebas) conserva su
  formato.
- Todo símbolo fuera de un header es `static`; los públicos llevan el prefijo del módulo. Ningún header
  puede llamarse como uno del sistema.
- Plazos con `clock_now_ms()`; fechas de registros con `CLOCK_REALTIME`.
- Cambiar una firma, un estado o el orden de arranque requiere PR aparte con el OK de los tres y
  actualizar `contratos.md`. Agregar métricas/opciones/funciones no.
- No reescribir la historia de git: se entrega el repo con su historia, y los commits los firma quien
  escribió el código. Código de terceros solo si lo publicó la cátedra en esta cursada (con atribución)
  o fue aprobado en el foro.
- La entrega es un tarball hecho desde un `git clone` (con `.git` e historia), no el ZIP de GitHub ni
  un link: la preentrega se observó por eso.
