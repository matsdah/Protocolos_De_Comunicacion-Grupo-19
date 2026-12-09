# EstoiSOCKS: proxy SOCKSv5 - Grupo 19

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
make test           # compila y corre los tests unitarios (24 suites)
make SAN=1          # compila con ASan y UBSan (antes, make clean)
make CFLAGS="-g -O0"  # compila sin optimizar, para depurar con gdb (antes, make clean)
make check-headers  # verifica que cada header compile solo
make stubs          # lista lo que falta implementar
make clean          # borra los artefactos
```

Pruebas de integración (después de `make`). `socks_test.sh` necesita además `python3` y, para un
caso, `curl`; si el sistema permite `unshare -rn --mount`, corre aislado con un DNS propio.
`signals_test.sh` necesita `nc`, `curl` y `python3`; `mng_test.sh`, `nc`, `python3` y `cc`;
`mng_proto_test.sh`, `nc`. Con el servidor apagado:

```sh
test/integration/mng_test.sh                   # el cliente: subcomandos y códigos de salida
test/integration/mng_proto_test.sh             # el protocolo de administración, directo con nc
test/integration/mng_addr_test.sh              # -L en un comodín no arranca
test/integration/socks_test.sh                 # protocolo SOCKS y 500 clientes simultáneos
test/integration/signals_test.sh               # cierre con Ctrl+C / SIGTERM
make clean && make SAN=1 && test/integration/socks_test.sh            # con ASan y UBSan
SOCKS_TEST_WRAPPER="valgrind --error-exitcode=99 --leak-check=full --track-fds=yes" \
    test/integration/socks_test.sh                                      # bajo valgrind
```

Cada uno muestra qué casos pasan y cuáles fallan, y termina con un resumen *hopefully* estoico.

## Ejecución

### Servidor

El servidor, EstoiSOCKSv5, es el ejecutable `bin/socks5d`.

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
| `-h`, `-v` | Ayuda y versión | – |

Las credenciales del administrador se leen de `SOCKS5_ADMIN_USER` y `SOCKS5_ADMIN_PASS` (no de la
línea de comandos, donde quedarían visibles en `ps`). Si faltan, el servidor no arranca.

Para apagar el servidor, desde la terminal `Ctrl+C`. Es la señal estoica de `SIGNT`:

- **Una vez**: deja de aceptar clientes nuevos y espera a que terminen las conexiones abiertas. Si no hay ninguna, sale enseguida.
- **Dos veces**: sale en el acto.

### Ejemplos de Uso

Con el servidor ya arrancado en otra terminal. Navegar a través del proxy con curl:

```sh
curl -x socks5h://juan:clave@127.0.0.1:1080 http://example.org
curl -x socks5://juan:clave@127.0.0.1:1080 http://example.org    # curl resuelve el nombre y le pasa una IP al proxy
curl -x socks5h://juan:mala@127.0.0.1:1080 http://example.org    # contraseña incorrecta: tiene que fallar
curl -x socks5h://juan:clave@127.0.0.1:1080 http://noexiste.invalid   # nombre inexistente: falla con el código 0x04
```

`socks5h` hace que el nombre lo resuelva el proxy. Con `socks5`, lo resuelve curl.

### Cliente de administración

`bin/client` ejecuta un subcomando por invocación y termina. El usuario no escribe el protocolo: el
cliente arma los mensajes de `docs/protocolo-mng.txt`, interpreta las respuestas y las muestra.

```sh
export SOCKS5_ADMIN_USER=admin SOCKS5_ADMIN_PASS=secreto
./bin/client add-user pablito pass1234      # Usuario pablito agregado sin reiniciar el servidor (en caliente).
./bin/client users                          # lista de usuarios
./bin/client metrics                        # conexiones, bytes, respuestas por código...
./bin/client -P 9090 set idle_timeout_ms 60000
./bin/client config
```

Después de agregar a pablito, ya podés usar `curl -x socks5h://pablito:pass1234@...`.

Para ver el registro de accesos (quién se conectó a dónde y cuándo): `cat /tmp/access.log`

| Subcomando | Qué hace | Salida |
|------------|----------|--------|
| `add-user <usuario> <clave>` | Agrega un usuario del proxy | `Usuario <usuario> agregado.` |
| `del-user <usuario>` | Borra un usuario (sus conexiones abiertas siguen) | `Usuario <usuario> borrado.` |
| `passwd <usuario> <clave>` | Cambia la contraseña | `Clave de <usuario> cambiada.` |
| `users` | Lista los usuarios | Un usuario por línea |
| `metrics` | Conexiones, túneles, bytes, respuestas por código, uptime | `clave valor` por línea |
| `config` | La configuración modificable | `clave valor` por línea |
| `set <opción> <valor>` | Cambia una opción sin reiniciar | `<opción> = <valor>.` |

Opciones: `-L <dirección>` y `-P <puerto>` (por defecto `127.0.0.1:8080`), `-h` y `-v`. `-L` acepta
solo una IPv4 o IPv6 numérica, igual que el servidor: un nombre (por ejemplo `localhost`) da código 2.
Así el cliente no consulta el DNS y la sesión entera tiene un único plazo de 10 s. Los errores van a
la salida de errores con el código del protocolo: `Error: el usuario ya existe (USER_EXISTS)`.

| Código de salida | Significado |
|------------------|-------------|
| 0 | El subcomando se completó (también `-h` y `-v`) |
| 1 | El servidor rechazó el subcomando (`-ERR`, por ejemplo `USER_EXISTS`) |
| 2 | Uso incorrecto, subcomando desconocido u operando inválido: no se envía nada |
| 3 | Sin conexión, credenciales ausentes o rechazadas, saludo inválido, plazo vencido o respuesta incompleta o mal formada. Si el subcomando cambiaba algo, el resultado quedó sin confirmar |

## Código de terceros

Los siguientes archivos fueron provistos por la cátedra (Juan F. Codagnone) durante la cursada. Cada
uno lo indica en su encabezado (`Origen: cátedra`). Entraron al repositorio en el primer commit
(`6f21e9a`) ya con los primeros cambios del grupo, así que el historial no tiene la versión original:

- En `src/lib/`: `buffer`, `netutils`, `parser`, `parser_utils`, `selector`, `stm` y `tests.h`; en
  `test/unit/`, sus `*_test.c`. El grupo modificó `buffer.h`, `parser.c`, `parser_utils.c`, `selector` y `stm`
  (ver `docs/contratos.md`, §10, y `docs/decisiones.md`, §7), y pasó todo `src/lib/` al estilo del grupo.
- `src/server/src/args.c` y `src/server/include/args.h` (parseo de argumentos de línea de comandos).
- `catedra/ejemplo/main.c`, `catedra/ejemplo/socks5nio.c`.
