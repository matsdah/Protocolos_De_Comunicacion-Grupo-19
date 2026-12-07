# EstoiSocks: proxy SOCKSv5 - Grupo 19

Trabajo Práctico Especial de **Protocolos de Comunicación** (ITBA), 2º cuatrimestre 2026.

Integrantes:

- Andrioli, Mateo (64042)
- Giambelluca, Santino (64697)
- Serrano, Antonio (69525)

## Estructura del repositorio

| Ruta | Contenido |
|------|-----------|
| `docs/enunciado-2026-2-r0.txt` | Enunciado del TP (revisión 0). |
| `docs/notas-diseno-protocolo.txt` | Notas de clase sobre diseño del protocolo de monitoreo. |
| `docs/decisiones.md` | Decisiones de diseño y puntos pendientes. |
| `docs/pruebas-de-carga.md` | Diseño de las pruebas de carga. |
| `docs/division-trabajo.md` | Reparto de responsabilidades. |
| `docs/contratos.md` | Contratos entre módulos: leer antes de programar. |
| `docs/protocolo-mng.txt` | Especificación del protocolo de administración (SOCKS5-ADMIN). |
| `src/<capa>/include/`, `src/<capa>/src/` | Headers y fuentes de cada capa. |
| `src/lib/` | Librerías base de la cátedra. |
| `src/shared/` | Lo que comparten servidor y cliente. |
| `src/server/` | Servidor proxy y de administración. |
| `src/client/` | Cliente de administración. |
| `test/unit/` | Tests unitarios. |
| `test/integration/` | Pruebas de integración (`mng_test.sh`: administración; `mng_addr_test.sh`: `-L` en un comodín; `socks_test.sh`: SOCKS de punta a punta y 500 clientes). |
| `test/stress/` | Pruebas de carga: planes de JMeter, entorno con network namespaces (`netns.sh`) y muestreo (`observe.sh`). |
| `catedra/ejemplo/` | Ejemplo de la cátedra (`main.c`, `socks5nio.c`) usado como referencia; no se compila. |
| `Makefile` | Construcción del proyecto. |
| `TODO.md` | Lista de tareas pendientes. |
| `LICENSE` | Licencia (MIT) del código del grupo. |

## Compilación

Requiere un entorno Linux (o WSL) con `gcc` y `make`. Para los tests unitarios hace falta
la librería [check](https://libcheck.github.io/check/):

```sh
sudo apt install build-essential pkg-config check
make                # compila bin/socks5d y bin/client (optimizado y con símbolos: -O2 -g)
make test           # compila y corre los tests unitarios
make SAN=1          # compila con ASan y UBSan (antes, make clean)
make CFLAGS="-g -O0"  # compila sin optimizar, para depurar con gdb (antes, make clean)
make check-headers  # verifica que cada header compile solo
make stubs          # lista lo que falta implementar
make clean          # borra los artefactos
```

Pruebas de integración (después de `make`). `socks_test.sh` necesita además `python3` y, para un
caso, `curl`; si el sistema permite `unshare -rn --mount`, corre aislado con un DNS propio.
`signals_test.sh` necesita `nc`, `curl` y `python3`:

```sh
test/integration/mng_test.sh
test/integration/mng_addr_test.sh              # -L en un comodín no arranca (R-11)
test/integration/socks_test.sh                 # protocolo SOCKS y 500 clientes simultáneos
test/integration/signals_test.sh               # cierre ordenado ante SIGTERM y SIGINT (~1 min)
make clean && make SAN=1 && test/integration/socks_test.sh            # con ASan y UBSan
SOCKS_TEST_WRAPPER="valgrind --error-exitcode=99 --leak-check=full --track-fds=yes" \
    test/integration/socks_test.sh                                      # bajo valgrind
```

## Ejecución

### Servidor

El servidor, EstoiSocks, es el ejecutable `bin/socks5d`.

```sh
export SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=secreto
./bin/socks5d -u juan:clave
```

| Opción | Significado | Por defecto |
|--------|-------------|-------------|
| `-l <dir>` | Dirección del proxy SOCKS | `::` (IPv4 e IPv6) |
| `-p <puerto>` | Puerto del proxy SOCKS | `1080` |
| `-L <dir>` | Dirección de la administración: una IP concreta, no `0.0.0.0` ni `::` | `127.0.0.1` |
| `-P <puerto>` | Puerto de la administración | `8080` |
| `-u <user>:<pass>` | Usuario del proxy (hasta 10) | – |
| `-N` | Deshabilita los disectores de credenciales | habilitados |
| `-h`, `-v` | Ayuda y versión | – |

Las credenciales del administrador se leen de `SOCKS5_ADMIN_USER` y `SOCKS5_ADMIN_PASS` (no de la
línea de comandos, donde quedarían visibles en `ps`). Si faltan, el servidor no arranca.

Archivos que escribe en el directorio actual:

| Archivo | Contenido | Formato |
|---------|-----------|---------|
| `access.log` | Un registro por acceso: quién se conectó a dónde y cuándo | `docs/contratos.md` §8 |
| `credentials.log` | Credenciales POP3 capturadas (permisos `0600`) | `docs/contratos.md` §8 |

### Cliente de administración

```sh
export SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=secreto
./bin/client                         # interactivo
printf 'METRICS\nUSERS\n' | ./bin/client   # automatizado
```

Opciones: `-L <dir>` y `-P <puerto>` (por defecto `127.0.0.1:8080`), `-h` y `-v`. Código de salida:
0 si todo salió bien, 1 si algún comando respondió `-ERR` (con la entrada redirigida) y 2 si no se pudo
conectar, autenticar o se perdió la conexión.

Comandos (detalle en `docs/protocolo-mng.txt`):

| Comando | Qué hace |
|---------|----------|
| `METRICS` | Métricas: conexiones, túneles, bytes, respuestas por código, uptime |
| `USERS` | Lista los usuarios del proxy |
| `ADDUSER <user> <pass>` | Agrega un usuario |
| `DELUSER <user>` | Borra un usuario (sus conexiones abiertas siguen) |
| `PASSWD <user> <pass>` | Cambia la contraseña |
| `CONFIG` | Lista la configuración modificable |
| `SET <opción> <valor>` | Cambia una opción sin reiniciar |
| `HELP`, `QUIT` | Ayuda y salida |

## Código de terceros

Los siguientes archivos fueron provistos por la cátedra (Juan F. Codagnone) durante la cursada. Cada
uno lo indica en su encabezado (`Origen: cátedra`). Entraron al repositorio en el primer commit
(`6f21e9a`) ya con los primeros cambios del grupo, así que el historial no tiene la versión original:

- En `src/lib/`: `buffer`, `netutils`, `parser`, `parser_utils`, `selector`, `stm` y `tests.h`; en
  `test/unit/`, sus `*_test.c`. El grupo modificó `buffer.h`, `parser.c`, `parser_utils.c`, `selector` y `stm`
  (ver `docs/contratos.md`, §10, y `docs/decisiones.md`, §7), y pasó todo `src/lib/` al estilo del grupo.
- `src/server/src/args.c` y `src/server/include/args.h` (parseo de argumentos de línea de comandos).
- `catedra/ejemplo/main.c`, `catedra/ejemplo/socks5nio.c`.
