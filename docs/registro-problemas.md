# Registro de problemas

Dificultades encontradas durante el diseño y la implementación, una entrada por cada una. Es la
base del §3 del informe ("Problemas encontrados durante el diseño y la implementación"). Los
ejemplos reproducibles pasan al §7 y los comportamientos SOCKS que se verifican, al §2.

## Cómo agregar una entrada

- Una entrada por dificultad, al final del archivo, en la misma rama donde se observó.
- Numeración correlativa `R-NN`. Las entradas no se borran: si algo cambia, se agrega una nueva
  que remite a la anterior.
- Si dos ramas agregan entradas a la vez, al integrar se conservan las de ambas y la segunda en
  integrarse corrige su número.
- Todos los campos son obligatorios. Lo que no corresponde se escribe `-`.

| Campo | Contenido |
|-------|-----------|
| Fecha | Día en que se observó. |
| Paso y rama | Paso del plan y rama de trabajo. |
| Responsable | Quien da seguimiento: A (Santi), B (Tony) o C (Mats). |
| Base y entorno | Commit, sistema, compilador y versión de `check`. |
| Caso reproducible | Comandos o entrada exacta. |
| Resultado esperado | Lo que debía pasar. |
| Resultado obtenido | Lo que pasó. |
| Decisión | Qué se hizo y por qué, con su fuente (RFC, decisión, contrato). |
| Prueba que lo verifica | Test o comando que lo demuestra. |
| Estado | Resuelto, Pendiente del grupo o Pendiente de la cátedra. |

---

## R-00 · Línea base

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 0, `main` sin cambios |
| Responsable | B (Tony) |
| Base y entorno | `6f21e9a`. WSL2 (kernel 6.6.87.2), Ubuntu 26.04.1 LTS, gcc 15.2.0, GNU Make 4.4.1, check 0.15.2, `ulimit -n` 10240. |
| Caso reproducible | `make clean`, y después `make`, `make check-headers`, `make test` y `make stubs`, guardando la salida y el código de salida de cada uno. |
| Resultado esperado | Todo termina con código 0 y los tests de la cátedra pasan. |
| Resultado obtenido | Los cuatro terminan con código 0. Pasan los 11 checks: buffer 1, netutils 2, parser 1, parser_utils 1, selector 5, stm 1. `make stubs` lista 19 stubs: 9 de B, 6 de C y 4 de A. Hay dos warnings en código provisto: `src/lib/parser.c:63` (`-Wsign-compare`) y `src/lib/selector.c:52` (`-Wunused-parameter`). El segundo vuelve a aparecer al compilar `selector_test.c`, que incluye `selector.c`. |
| Decisión | Estos dos warnings son la base. Ningún paso debe agregar warnings nuevos. No se corrigen acá porque son código de la cátedra y no son de B. Además, `ulimit -n` ya está en 10240: con la fórmula de la decisión 20 daría 5056 clientes, mientras que con 1024 daría 448, por debajo de los 500 exigidos. Hay que revisar el límite en el entorno de la demo. |
| Prueba que lo verifica | Los mismos comandos sobre `6f21e9a`. |
| Estado | Resuelto |

## R-01 · Pruebas que fallaban en la base por una condición previa y no por su objetivo

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 1, `tony/paso1/hello-parser` |
| Responsable | B (Tony) |
| Base y entorno | `6f21e9a` con solo `test/unit/hello_test.c` agregado. Ubuntu 24.04.5 LTS x86_64, gcc 13.3.0, check 0.15.2. No depende del entorno. |
| Caso reproducible | Aplicar solo el test sobre la base (`git apply --include='test/unit/hello_test.c' …`) y ejecutar `make bin/hello_test && CK_VERBOSITY=verbose ./bin/hello_test`. |
| Resultado esperado | Cada prueba de un comportamiento nuevo falla en la base en la aserción que mide ese comportamiento. Un stub que no cumple ese comportamiento tiene que fallar justamente ahí. |
| Resultado obtenido | En la primera versión de las pruebas, 6 de las 17 fallas ocurrían en la aserción `PARSE_DONE`, que es una condición previa, y no en la que mide el objetivo. Son: bytes sobrantes (2 pruebas), `PARSE_DONE` que se mantiene, `NMETHODS=255` y métodos anotados (2 pruebas). Además, dos auxiliares (`assert_leftover` y `parse_offers`) hacían que `check` informara la línea del auxiliar y no la de la prueba. La causa está en `check`: cada prueba se corta en la primera aserción que falla. El stub devuelve siempre `PARSE_ERROR`, así que nunca se llegaba a evaluar el objetivo. |
| Decisión | En cada prueba, la aserción del objetivo va primero: primero los bytes que quedan, después el estado. Los auxiliares devuelven valores en vez de afirmar, y la verificación de bytes sobrantes pasó a ser la macro `ASSERT_LEFTOVER` para que `check` informe la línea de la prueba. La elección de método se prueba cargando a mano `offers_no_auth` y `offers_userpass`, que son campos documentados en `hello.h`, y no se pasa por el parser. |
| Prueba que lo verifica | El mismo caso. Ahora hay 17 F y cada una apunta a la línea y la aserción de su objetivo. Las 6 que pasan con el stub (versión inválida, `NMETHODS=0`, error que se mantiene, sin `0x00` permitido, ningún método aceptable, sin lugar para la respuesta) son pruebas de regresión: el stub las cumple legítimamente. `test_zero_methods_split` falla en la base por su condición previa (`PARSE_MORE`), porque su objetivo, el error, no se distingue de un stub que siempre falla. Por eso también es de regresión. |
| Estado | Resuelto |

## R-02 · `CK_VERBOSITY` no cambia la salida de los tests del repo

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 1, `tony/paso1/hello-parser` |
| Responsable | B (Tony) |
| Base y entorno | `6f21e9a`. Ubuntu 24.04.5 LTS x86_64, gcc 13.3.0, check 0.15.2. |
| Caso reproducible | `CK_VERBOSITY=verbose ./bin/hello_test` con `srunner_run_all(sr, CK_NORMAL)`, como en los tests existentes. |
| Resultado esperado | Una línea por prueba (`P`, `F` o `E`), para poder mostrar la evidencia de cada una. |
| Resultado obtenido | Solo aparece el resumen. `check` lee `CK_VERBOSITY` únicamente si el modo es `CK_ENV`. |
| Decisión | `hello_test.c` usa `CK_ENV`. Sin la variable se comporta igual que `CK_NORMAL`. Los tests de la cátedra no se tocan. Se puede proponer al grupo usar `CK_ENV` en los tests nuevos. |
| Prueba que lo verifica | `./bin/hello_test` muestra solo el resumen y `CK_VERBOSITY=verbose ./bin/hello_test` muestra las 23 líneas. |
| Estado | Resuelto. Usarlo en los demás tests queda pendiente del grupo. |

## R-03 · Saludo con `NMETHODS = 0`

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 1, `tony/paso1/hello-parser` |
| Responsable | B (Tony) |
| Base y entorno | `6f21e9a`. No depende del entorno. |
| Caso reproducible | Saludo `05 00`, entero o partido en dos lecturas. |
| Resultado esperado | `hello.h` no lo define. El RFC 1928 §3 indica que METHODS ocupa "1 to 255" bytes. |
| Resultado obtenido | Había dos opciones. La primera es tratarlo como mal formado (`PARSE_ERROR`): `handshake.c` pasa a `CONN_ERROR` y la conexión se cierra sin responder. La segunda es aceptarlo como una lista vacía y responder `05 FF`. |
| Decisión | `PARSE_ERROR`, porque sigue el formato del RFC y es el criterio propuesto en la revisión inicial. Consecuencia: el cliente no recibe `05 FF`. Falta confirmarlo con el grupo y, si se acepta, registrarlo en `decisiones.md` §2. |
| Prueba que lo verifica | `test_zero_methods`, `test_zero_methods_split` |
| Estado | Resuelto el 2026-12-06: el grupo eligió responder `05 FF` (lista vacía: ningún método aceptable), como microsocks y go-socks5; registrado en `decisiones.md` §2. `test_zero_methods`, `test_zero_methods_split` y `test_hello_zero_methods` lo verifican. |

## R-04 · La prueba contra la base del §4(c) fallaba en la misma copia de trabajo

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | Se vio en la auditoría del paso 1 y se registra en el 2, `tony/paso2/request-parser` |
| Responsable | B (Tony) |
| Base y entorno | `6f21e9a` con el patch del paso 1 en stage. WSL2, Ubuntu 26.04.1 LTS, gcc 15.2.0 (auditor). Se reprodujo en Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | En la rama del paso, con el patch aplicado con `--index`: `git checkout --detach 6f21e9a` y después `git apply --include='test/unit/hello_test.c' paso1-hello-parser.patch`. |
| Resultado esperado | Quedar en la base, sin cambios, con solo el test aplicado. |
| Resultado obtenido | `error: test/unit/hello_test.c: already exists in working directory`. La rama estaba en el mismo commit, así que `checkout` no tenía nada que cambiar y conservó todo lo que estaba en stage. La "base" no estaba limpia. |
| Decisión | Las pruebas contra la base se hacen siempre en un worktree aparte (`git worktree add --detach <dir> <base>`), que tiene su propio índice y no toca la copia principal. Se corrigió en la revisión 2 de la auditoría del paso 1. Los scripts de resumen ya lo hacían así. |
| Prueba que lo verifica | El §4(c) de la revisión 2, corrido tal como está escrito: 17 F, 6 P, 0 E, y el stage de la copia principal no cambia. |
| Estado | Resuelto |

## R-05 · Pedido con `RSV` distinto de cero

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 2, `tony/paso2/request-parser` |
| Responsable | B (Tony) |
| Base y entorno | `b7c731d`. No depende del entorno. |
| Caso reproducible | Pedido `05 01 01 01 7F 00 00 01 00 50`: RSV en `0x01`. |
| Resultado esperado | `request.h` no lo define. El RFC 1928 §4 indica que RSV vale `X'00'`. |
| Resultado obtenido | Había dos opciones. La primera es tratarlo como mal formado: `PARSE_ERROR` con `0x01`, y `handshake.c` responde y pasa a `LINGER`. La segunda es ignorar el campo y seguir. |
| Decisión | `PARSE_ERROR` con `0x01`, porque sigue el RFC y es lo que propuso la revisión inicial. Consecuencia: un cliente que no cumpla el RFC en este campo es rechazado en lugar de atendido. Falta confirmarlo con el grupo y, si se acepta, registrarlo en `decisiones.md` §2, en la rama `tony/docs/decisiones-socks` junto con R-03. |
| Prueba que lo verifica | `test_rsv_not_zero` |
| Estado | Resuelto el 2026-12-06: el grupo mantiene `PARSE_ERROR` con `0x01` (campo reservado, como microsocks); registrado en `decisiones.md` §2. |

## R-06 · Las pruebas leían memoria sin inicializar contra el stub

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 2, `tony/paso2/request-parser` |
| Responsable | B (Tony) |
| Base y entorno | `b7c731d` con solo `test/unit/request_test.c` agregado, en un worktree aparte. Ubuntu 24.04.5 LTS, gcc 13.3.0, check 0.15.2, valgrind 3.22.0. |
| Caso reproducible | Primera versión de las pruebas, con `struct socks_request out;` sin inicializar. Ejecutar `CK_FORK=no valgrind --track-origins=yes ./bin/request_test` contra el stub. |
| Resultado esperado | Fallas deterministas en la aserción del objetivo y ningún error de memoria. |
| Resultado obtenido | Las fallas caían en la aserción correcta, pero con valores que salían de la pila: `out.atyp == 32767`, `strlen(fqdn) == 6`, puerto 55781. Valgrind informó 29 errores en 13 contextos ("Conditional jump or move depends on uninitialised value"). Las pruebas daban por hecho que `request_parser_init` limpia `out`, y eso es justamente un comportamiento nuevo: el stub no lo hace. Con otra disposición de la pila, `strlen` sobre un `fqdn` sin terminador podía leer fuera del buffer y terminar en una E en lugar de una F. |
| Decisión | `out` empieza en cero en todas las pruebas (`= { 0 }`). La única excepción es `test_init_clears_request`, que lo llena con `0xAB` justamente para verificar la limpieza. Regla para las pruebas siguientes: **una prueba no puede depender del comportamiento que está probando para tener un estado inicial definido.** |
| Prueba que lo verifica | El mismo caso con la versión corregida: 0 errores de valgrind contra el stub y contra la implementación. Las fallas en la base muestran valores fijos (`out.atyp == 0`). |
| Estado | Resuelto |

## R-07 · El script de resumen seguía con argumentos inválidos

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | Se vio al verificar el paso 2a y se registra en el 2b, `tony/paso2/reply` |
| Responsable | B (Tony) |
| Base y entorno | `b7c731d` con el patch del paso 2a. WSL2, Ubuntu 26.04.1 LTS, gcc 15.2.0. Se reprodujo en Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | `bash resumen-paso.sh "DIRW/paso2a-request-parser.patch" b7c731d request`: a la ruta le falta el `$` de la variable. |
| Resultado esperado | Que el script se detenga enseguida con un mensaje claro. |
| Resultado obtenido | El script siguió. Falló `realpath`, el SHA-256 quedó vacío y la prueba contra la base no se ejecutó (`can't open patch ''`), pero el resumen terminó igual con `F= P= E=` vacíos, como si fuera un resultado parcial. Además, el auditor observó que el procedimiento manual usaba una ruta fija (`/tmp/base-paso2a`) seguida de `git worktree remove --force` sin verificar que el worktree se hubiera creado: si la creación fallaba, se podía borrar una copia anterior. |
| Decisión | Antes de empezar, el script verifica que exista el patch, que la base sea un commit del repositorio y que exista `test/unit/<suite>_test.c`; si algo falla, termina con código 2. La prueba contra la base usa `mktemp -d`, solo borra el worktree si lo creó y, si no obtiene resultados, termina con código 1. El procedimiento manual de la auditoría del paso 2a (revisión 2) sigue la misma regla. |
| Prueba que lo verifica | Ruta inválida: "error: no existe el patch …" con código 2. Base inválida: "error: '…' no es un commit …" con código 2. Argumentos correctos: F = 16, P = 5, E = 0. |
| Estado | Resuelto. El §4(c) de la auditoría del paso 1 todavía usa una ruta fija; queda a decisión de Tony actualizarlo. |

## R-08 · La decisión 14 no cubre todos los errores posibles

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 2, `tony/paso2/reply` |
| Responsable | B (Tony) |
| Base y entorno | `17f46b8`. Ubuntu 24.04.5 LTS, gcc 13.3.0, glibc 2.39. |
| Caso reproducible | `reply_from_errno` con `EACCES`, `EPERM`, `ENETDOWN`, `EHOSTDOWN` o `EADDRNOTAVAIL`, y `reply_from_gai` con `EAI_FAIL`, `EAI_NODATA` (−5) o `EAI_ADDRFAMILY` (−9). |
| Resultado esperado | Que la decisión 14 indique qué responder ante cada error. |
| Resultado obtenido | La decisión nombra `ECONNREFUSED`, `ENETUNREACH`, `EHOSTUNREACH`, el vencimiento del plazo, el nombre inexistente y `ECONNRESET`; asigna `0x01` a la falla temporal del DNS, a la falta de memoria o descriptores y al pedido mal formado, y `0x08` a la familia no soportada. El resto no está cubierto. Además, con `-D_POSIX_C_SOURCE=200809L`, glibc no define `EAI_NODATA` ni `EAI_ADDRFAMILY` (solo los expone con `_GNU_SOURCE`), así que el código no puede nombrarlos. En una prueba con `/etc/hosts`, glibc 2.39 devolvió `EAI_NONAME` (−2) para un nombre que solo tiene IPv4 pedido como IPv6, para un nombre inexistente y para el nombre vacío. No se probó con un DNS real. |
| Decisión | Todo lo que la decisión no nombra se responde `0x01` y nunca `0x00`: las pruebas recorren rangos completos de valores para garantizarlo. `EAI_FAMILY` se responde `0x08`, como lectura de "familia no soportada". Propuestas para el grupo, a tratar en `tony/docs/decisiones-socks`: `EACCES` y `EPERM` (lo rechazó un firewall local) → `0x02`; `ENETDOWN` → `0x03`; `EHOSTDOWN` → `0x04`; `EAI_FAIL` y `EAI_NODATA` → `0x04`, si en el paso del resolver se comprueba que glibc los devuelve. |
| Prueba que lo verifica | `test_errno_unlisted`, `test_gai_general_failure`, `test_errno_never_success`, `test_gai_never_success` |
| Estado | Resuelto el 2026-12-06. No hay un estándar: se compararon microsocks, go-socks5 y 3proxy (Tor y Dante no se pudieron consultar) y se eligió lo coherente con la decisión 14: `ENETDOWN` → `0x03`, `EHOSTDOWN` y `EAI_FAIL` → `0x04`, `EACCES` y `EPERM` siguen en `0x01` (`0x02` queda para la política del proxy). `EAI_NODATA` → `0x04` (R-35). Registrado en `decisiones.md` §2; lo verifican las pruebas de `reply_test.c`. |

## R-09 · El comando de la verificación extra omitía los flags del proyecto y ocultaba el error

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 2, `tony/paso2/reply` |
| Responsable | B (Tony) |
| Base y entorno | `17f46b8` con el patch del paso 2b, en una copia limpia. Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | Compilar la prueba de propiedades de `reply_marshall` con `gcc -std=c11 …` sin `-D_POSIX_C_SOURCE=200809L`, y con `2>/dev/null` delante de `&&`. |
| Resultado esperado | Que se compile y corra, o que el error se vea. |
| Resultado obtenido | No compiló: sin ese flag, `<netdb.h>` no declara `EAI_NONAME`, `EAI_AGAIN` y los demás que usa `reply.c`. Como la salida de errores estaba descartada, la verificación no imprimió nada, ni resultado ni error, y la falta pasaba inadvertida. El Makefile siempre agrega el flag, así que el código del patch no tiene el problema: el problema estaba solo en el comando de verificación. |
| Decisión | Los comandos de verificación extra usan los flags obligatorios del Makefile (`-std=c11 -pedantic -D_POSIX_C_SOURCE=200809L`) y no descartan la salida de errores. Regla general, junto con R-07: **una herramienta de verificación nunca oculta una falla propia.** |
| Prueba que lo verifica | El comando del §7 de la auditoría del paso 2b, corrido tal como está escrito en una copia limpia. |
| Estado | Resuelto |

## R-10 · Huecos en la verificación extra del paso 2b

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | Se vio en la auditoría del paso 2b y se registra en el 2c, `tony/paso2/policy` |
| Responsable | B (Tony) |
| Base y entorno | `17f46b8` con el patch del paso 2b. WSL2, Ubuntu 26.04.1 LTS, gcc 15.2.0 (auditor). Se reprodujo en Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | (a) Un `reply_marshall` que, sin lugar, escribe un byte dentro de la reserva, no avanza el cursor y retorna `false` (mutante 6 del paso 2b). (b) Comandos del §7 con la forma `./prueba \| grep … \| head -1`. |
| Resultado esperado | (a) Que la prueba de propiedades lo detecte. (b) Ver el código de salida de cada prueba. |
| Resultado obtenido | (a) La primera versión del harness comparaba el valor de retorno, la cantidad de bytes y el prefijo, pero no el contenido físico del buffer fuera de lo escrito: dio 0 diferencias contra ese mutante. (b) En una tubería, el código de salida que se ve es el del último filtro. No se distinguía una falla esperada de un mutante de una falla del procedimiento. |
| Decisión | (a) Todo lo que no debía escribirse se llena con un byte centinela aleatorio en cada caso y se verifica después, haya habido lugar o no. (b) La verificación extra se hace con un script que guarda la salida completa de cada ejecutable, informa su código de salida antes de filtrar y avisa si un mutante no compila o no se puede aplicar o revertir. |
| Prueba que lo verifica | Con el harness nuevo, el mutante 6 del paso 2b da 376 996 diferencias (antes 0). `verificacion-extra-paso2b.sh` informa `exit=` para cada ejecutable. |
| Estado | Resuelto |

## R-11 · `policy.h` no define qué es un destino "local"

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 2, `tony/paso2/policy` |
| Responsable | B (Tony), con A (Santi) para `main` |
| Base y entorno | `0b31b4e`. Ubuntu 24.04.5 LTS, gcc 13.3.0, glibc 2.39. |
| Caso reproducible | Servidor en `192.168.1.50` arrancado con `-L 0.0.0.0`; un usuario del proxy pide `CONNECT 192.168.1.50:8080`. |
| Resultado esperado | La regla 3 de `policy.h` rechaza un destino "local" cuando la administración escucha en un comodín, pero no define "local". |
| Resultado obtenido | Opciones evaluadas: solo loopback; las IPs de las interfaces con `getifaddrs` (no es POSIX y la lista envejece); comparar después de conectar (cambia contratos y ocupa sesiones de la administración); la tabla de rutas por `NETLINK_ROUTE` (demasiado complejo para este hito); y prohibir que la administración escuche en un comodín. Además, `listener_open` interpreta `-L` con `getaddrinfo` y `AI_NUMERICHOST`, que acepta siete formas del comodín además de `0.0.0.0` y `::` (`0`, `0.0`, `000.000.000.000`, `0::0`, `::0`, `0:0:0:0:0:0:0:0`, `::ffff:0.0.0.0`): una validación sobre el texto no alcanza. |
| Decisión | Se propone al grupo la opción D: si la dirección de la administración, ya interpretada y normalizada, es un comodín, el servidor termina con un error de configuración (en `main.c`, después del `listener_open` de la administración). Mientras tanto, `policy` aplica la regla 3 **solo para loopback**, que es un subconjunto válido para cualquier opción: con un comodín IPv4 rechaza `127.0.0.0/8`; con uno IPv6 (que acepta también IPv4, porque `listener.c` deja `IPV6_V6ONLY` en 0) rechaza además `::1`. El detalle está en `propuesta-policy-comodin.md`. |
| Prueba que lo verifica | `test_ipv4_wildcard_loopback_denied`, `test_ipv6_wildcard_loopback_denied`. La IP de LAN con un comodín no está cubierta a propósito: depende de la decisión. |
| Estado | Resuelto el 2026-12-06: el grupo aprobó la opción D (decisión 24). `main.c` rechaza la dirección con `addr_is_unspecified()` después del `listener_open` de la administración; lo verifican `addr_test.c` y `test/integration/mng_addr_test.sh` (siete formas del comodín, y `-L 127.0.0.1` arranca). `policy` conserva la regla 3 como defensa. Se permite una IP concreta que no sea loopback, declarada como limitación. |

## R-12 · Sin administración registrada, la política permitía un destino que no es IP

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | 2, `tony/paso2/policy`; se vio en la auditoría de la primera versión del patch |
| Responsable | B (Tony) |
| Base y entorno | `0b31b4e` con la primera versión del patch del paso 2c. WSL2, Ubuntu 26.04.1 LTS, gcc 15.2.0 (auditor). Se reprodujo en Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | `policy_set_management(NULL)` y después `policy_allows(NULL)`, o un destino con familia `AF_UNIX`. |
| Resultado esperado | Rechazo: la decisión D3 de la auditoría dice que un destino que no es IP se rechaza. |
| Resultado obtenido | Se permitía. `policy_allows()` retornaba `true` apenas veía que no había administración registrada, antes de validar el destino. Las pruebas no lo detectaban porque solo probaban el destino inválido **con** administración registrada. |
| Decisión | Validar el destino primero y recién después mirar si hay administración. Se agrega `test_invalid_destination_denied_without_management`. |
| Prueba que lo verifica | Con el `policy.c` anterior, la prueba nueva falla ("NULL debía rechazarse"); con el corregido, pasa. |
| Estado | Resuelto |

## R-13 · El script de resumen no verificaba que el stage fuera el patch indicado

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-02 |
| Paso y rama | Se vio al integrar el paso 2c y se registra en el 3a, `tony/paso3/handshake` |
| Responsable | B (Tony) |
| Base y entorno | `0b31b4e` con la versión 2 del patch del 2c en stage. WSL2, Ubuntu 26.04.1 LTS, gcc 15.2.0. Se reprodujo en Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | Con la versión 2 en stage, ejecutar `resumen-paso.sh` pasándole el archivo de la versión 1, que había quedado con el mismo nombre en la carpeta de descargas. |
| Resultado esperado | Que el script avise que el stage no corresponde al patch indicado. |
| Resultado obtenido | El script siguió y mezcló versiones: mostró el SHA-256 de la versión 1, compiló y probó el stage de la versión 2 (14 checks) e hizo la prueba contra la base con el test de la versión 1 (F = 8 en lugar de 9). Nada en la salida indicaba la mezcla. |
| Decisión | Antes de empezar, el script aplica el patch sobre la base en un índice temporal y compara el árbol resultante con el del stage (`git write-tree`). Si no coinciden, termina con código 2. Se compara el árbol y no el texto del diff, para no depender de la versión de git. Además, al bajar una versión nueva de un archivo se usa un nombre distinto. |
| Prueba que lo verifica | Mismo caso: "error: el stage no coincide con el patch … aplicado sobre 0b31b4e", con código 2. Con el patch correcto: `stage == base + patch: SÍ`. |
| Estado | Resuelto |

## R-14 · `conn_test.c` reemplaza las funciones de `handshake.h` y `connect.h`

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 3, `tony/paso3/handshake` |
| Responsable | B (Tony) |
| Base y entorno | `7d63a34` (merge de `main` en la rama del paso 3). Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | Agregar a `handshake.c` (o a `connect.c`) una función pública que no esté en su header y compilar `bin/conn_test`. |
| Resultado esperado | Que `conn_test` siga enlazando. |
| Resultado obtenido | `conn_test.c` define sus propias versiones de todas las funciones de `handshake.h` y `connect.h` (contratos.md §11), y el enlazador no trae `handshake.o` ni `connect.o` de `libserver.a`. Si alguno de esos objetos exportara un símbolo más que alguien usara, el enlazador lo traería y habría definiciones duplicadas. No es un error del código: es una restricción de diseño que no está escrita. |
| Decisión | `handshake.c` y `connect.c` exportan **exactamente** las funciones de su header; todo lo demás es `static`. Se verifica con `nm -g --defined-only` sobre el objeto. Conviene agregarlo a `contratos.md` §12 en la rama de documentación. |
| Prueba que lo verifica | `nm -g --defined-only obj/server/handshake.o` lista solo las 13 funciones de `handshake.h`; `bin/conn_test` enlaza y pasa (13 checks). |
| Estado | Resuelto en `handshake.c`; se aplica también a `connect.c` en el paso 3b. |

## R-15 · `handshake_succeed` anunciaba éxito sin un origen conectado

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 3, `tony/paso3/handshake` (v2 del patch) |
| Responsable | B (Tony); lo detectó la auditoría externa del paso 3a |
| Base y entorno | `7d63a34`. Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | Llamar a `handshake_succeed` con `origin_fd == -1`, o con un fd del que `getsockname` no devuelve una dirección IP (una tubería, un socket `AF_UNIX`). |
| Resultado esperado | Ningún `0x00`: sin un origen conectado no hay túnel que anunciar. |
| Resultado obtenido | En la v1 se respondía `05 00 00 01 0.0.0.0:0`, se marcaba `connected`, se contaba un éxito y se registraba `CONNECT`; después `reply_write_done` pasaba a `COPY`. La prueba `test_succeed_without_bound_address` exigía ese comportamiento. La prueba de éxito usaba un socket con `bind` pero sin conectar, así que tampoco verificaba la precondición. |
| Decisión | `handshake_succeed` exige `origin_fd >= 0` y que `getsockname` devuelva `AF_INET` o `AF_INET6`. Si no, delega en `handshake_fail(0x01)`: no marca `connected`, cuenta `replies_01` y registra `REJECT`. Que el socket esté conectado lo confirma `connect.c` antes de llamarla (paso 3b: `SO_ERROR` y `getpeername`); queda escrito como precondición. |
| Prueba que lo verifica | `test_succeed_without_origin_rejects`, `test_succeed_without_local_address_rejects` y `test_succeed_reports_bound_address`, que ahora usa un socket TCP conectado por loopback (`handshake_test.c`). El mutante 10 restituye el comportamiento de la v1 y el 11 quita la verificación de familia: los dos quedan detectados. |
| Estado | Resuelto. |

## R-16 · Los scripts de verificación podían terminar bien con fallas

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | Detectado en la auditoría del paso 3a (revisiones 1 y 2); se registra al empezar `tony/paso3/connect` |
| Responsable | B (Tony); lo detectó la auditoría externa |
| Base y entorno | `resumen-paso.sh` y `verificacion-extra.sh` hasta la versión del 3a v1 (fuera del repo). Ubuntu 24.04.5 LTS y WSL. |
| Caso reproducible | `pruebas-de-los-scripts.sh` arma cada caso en un worktree aparte: un desbordamiento de `int` en `handshake_fail`, una fuga de 7 bytes solo en `main.c`, un mutante cuyo `Espera-test` no falla, un mutante que hace caer otra prueba, una copia de trabajo distinta del stage. |
| Resultado esperado | Que el script termine con un código distinto de 0 y diga qué falló. |
| Resultado obtenido | El resumen terminaba con `make clean`: código 0 aunque algo hubiera fallado, y sin `bin/` para las integraciones. Verificaba el índice, pero `make` compila la copia de trabajo. UBSan informa y sigue: con el desbordamiento, "19 suites al 100 %" y 12 `runtime error` en el log. Los informes de los sanitizers de los servidores de `mng_test.sh` y `signals_test.sh` iban a un `stderr` que esas pruebas borran: con la fuga, "diagnósticos: 0 \| PASA". `verificacion-extra.sh` no exigía qué pruebas tenía que hacer fallar cada mutante ni que el original pasara, una `E` era solo un aviso, y no dejaba `entorno.txt`. El valgrind contra la base usaba otras opciones y no mostraba las fugas. |
| Decisión | Versión `2026-12-03 r3` de los scripts: exigen copia de trabajo == stage; cada comando deja su log y su código en `codigos.tsv`, y el script sale con 1 ante cualquier falla; UBSan con `halt_on_error=1`; los informes de ASan, LSan y UBSan van a archivos propios (`log_path`) por comando y se copian a `san-diag/`; cada mutante declara `Espera-test` y `Espera-extra`, y una `E` es falla; valgrind contra la base con las mismas opciones que con el patch, y las fugas se informan; todo queda en un `.tar.gz` con `entorno.txt`. |
| Prueba que lo verifica | `pruebas-de-los-scripts.sh`: 15 escenarios con el código exigido. Sobre los mismos patches, la primera versión del resumen terminaba con 0 ante el desbordamiento, y la del 3a v2 informaba "diagnósticos: 0" para `mng_test.sh` con la fuga. |
| Estado | Resuelto en los scripts (fuera del repo). |

## R-17 · La prueba de humo aceptaba resultados incorrectos

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | Detectado en la auditoría del paso 3a (revisión 1); se registra al empezar `tony/paso3/connect` |
| Responsable | B (Tony); lo detectó la auditoría externa |
| Base y entorno | `paso3a-humo.sh` de la v1 del 3a (fuera del repo). Python 3. |
| Caso reproducible | Un servidor simulado que responde `05 02` y cierra; otro que corta con RST; otro que manda un byte de más. Una salida de `METRICS` con `replies_07 30`. |
| Resultado esperado | Que la prueba informe `FALLA` en los tres servidores y no acepte `30` como `3`. |
| Resultado obtenido | Tras recibir los bytes esperados no leía más: el cierre pasaba como "sigue abierta". Comparaba las métricas por subcadena. Un RST hacía caer el cliente de Python, sin una línea `FALLA <caso>`. |
| Decisión | Tras los bytes esperados, una lectura acotada de 0,5 s distingue cierre, RST, bytes de más y espera. Cada métrica se compara por nombre y valor exactos, y tiene que aparecer una vez. `access.log` se compara por los códigos de cada `REJECT`. |
| Prueba que lo verifica | `pruebas-de-los-scripts.sh`: los cuatro servidores simulados y la métrica `replies_07 30`. |
| Estado | Resuelto en la prueba de humo del 3a v2; la del 3b la hereda. |

## R-18 · Pruebas de `connect.c` que fallaban en la base por la condición previa

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 3, `tony/paso3/connect` |
| Responsable | B (Tony) |
| Base y entorno | `e3cf1e4` (paso 3a). Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | Primera versión de `connect_test.c`, corrida contra el stub de `connect.c`. |
| Resultado esperado | Que cada prueba falle por la aserción de su objetivo (como exige el criterio de discriminación). |
| Resultado obtenido | Las 15 pruebas fallaban, pero las de `connect_ready` y `connect_timeout` llamaban antes a `connect_start` y fallaban ahí, sin llegar a la función que probaban. Otras verificaban primero el estado que retorna `connect_start` y después el código de error. Es el mismo error de R-01. |
| Decisión | Las pruebas de `connect_ready` y `connect_timeout` arman el origen a mano, como lo deja `connect_start` (`pending_origin`). Las demás guardan el estado y verifican primero el objetivo (el código de error, el plazo, el socket entregado) y al final el estado. |
| Prueba que lo verifica | Contra el stub, las 20 pruebas de `connect_test.c` fallan con F en la aserción de su objetivo (tabla del §5 de la auditoría del 3b). |
| Estado | Resuelto antes de entregar. |

## R-19 · Una prueba de `connect.c` recorría caminos distintos según el sistema

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 3, `tony/paso3/connect` (v2 del patch; la v1 no se commiteó) |
| Responsable | B (Tony); lo detectó `verificacion-extra.sh` en el WSL de Tony, antes de la auditoría |
| Base y entorno | `e3cf1e4`. Ubuntu 24.04.5 LTS sin IPv6 y WSL con IPv6, gcc 13.3.0 y 15.2.0. |
| Caso reproducible | Mutante 9 de la v1 (corta el recorrido de candidatas cuando una no se puede iniciar) contra `test_next_candidate_after_failure`, que usaba la lista de `getaddrinfo(NULL, puerto)`: `::1` primero y `127.0.0.1` después. |
| Resultado esperado | Que la prueba detecte al mutante en cualquier sistema. |
| Resultado obtenido | Sin IPv6, `socket(AF_INET6)` falla en el acto: la falla pasa por el recorrido de `connect_start` y el mutante se detecta. Con IPv6, `connect()` a `::1` queda en curso y el rechazo llega por `SO_ERROR`, por otro camino (`connect_ready` → `connect_start`): el recorrido que corta el mutante no se ejecuta y el mutante sobrevive. La auditoría de la v1 había anotado la diferencia de IPv6, pero no que cambiaba el camino probado. |
| Decisión | Cada camino tiene su prueba determinista, con candidatas armadas a mano: `test_next_candidate_after_immediate_failure` (la primera la rechaza la política, sin abrir un socket) y `test_next_candidate_after_timeout` (la primera, en curso, vence su plazo). La prueba con `getaddrinfo` queda para verificar que una lista real se recorre y se libera, sin ser la evidencia de ningún mutante cuyo camino dependa del sistema. Se agrega el mutante 13, para el camino de la falla que llega después. Un primer intento de esa prueba hacía que `connect.c` conectara al destino que no responde: con el mutante 2 (socket bloqueante) se colgaba y daba `E`. Ahora la primera candidata se arma a mano, ya en curso. |
| Prueba que lo verifica | Los mutantes 9 y 13 se detectan por aserción con las pruebas nuevas, que no dependen de IPv6; los 13 mutantes, sin `E`. |
| Estado | Resuelto en la v2 del patch. |

## R-20 · Un intento vencido podía darse por conectado

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 3, `tony/paso3/connect` (v3 del patch) |
| Responsable | B (Tony); lo detectó la auditoría externa del 3b v2 |
| Base y entorno | `e3cf1e4`. Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | (1) El socket del origen queda listo después del plazo del intento, pero antes del barrido de plazos: `main.c` atiende los eventos del selector y recién después llama a `conn_tick()`, que barre cada 250 ms. (2) Varias candidatas que fallan en el acto mientras el reloj avanza. |
| Resultado esperado | Ningún intento se confirma después de su plazo, y no se inicia una candidata después del plazo total (decisión 13). |
| Resultado obtenido | (1) `connect_ready()` confirmaba el socket y llamaba a `handshake_succeed()`, hasta unos 250 ms tarde. (2) `connect_start()` tomaba una sola muestra del reloj para todo el recorrido: podía iniciar otra candidata con el total ya vencido, y el plazo relativo que recibe `conn_set_deadline()` se sumaba a una muestra posterior, corriendo el vencimiento. |
| Decisión | `struct connect_ctx` guarda el vencimiento absoluto del intento (`attempt_deadline`, el menor entre el del intento y el total). `connect_ready()` lo verifica antes que nada: si venció, el intento cuenta como vencido (`0x06`) aunque haya conectado. `connect_start()` lee el reloj antes de cada candidata, y a `conn_set_deadline()` le pasa lo que falta según una muestra nueva. El campo es de `connect.h` (de Tony): no cambia ninguna firma (`contratos.md` §13). |
| Prueba que lo verifica | `test_late_ready_is_timeout` y `test_total_rechecked_per_candidate`, con un reloj de juguete; `test_start_attaches_nonblocking_socket` y `test_attempt_deadline_capped_by_total` verifican el vencimiento absoluto. Las cuatro fallan con el `connect.c` de la v2. Mutantes 14 y 15. |
| Estado | Resuelto. |

## R-21 · La prueba de humo del 3b no verificaba el BND de cada conexión

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | Detectado en la auditoría del 3b (revisiones 1 y 2); se registra al empezar `tony/paso3/integracion` |
| Responsable | B (Tony); lo detectó la auditoría externa |
| Base y entorno | `paso3b-humo.sh` hasta la versión v3 (fuera del repo). Python 3. |
| Caso reproducible | Un proxy simulado que responde un `BND.PORT` distinto de cero que no es el de la conexión; dos túneles seguidos en los que el segundo responde el puerto del primero. |
| Resultado esperado | Que el humo falle en los dos casos. |
| Resultado obtenido | La primera versión aceptaba cualquier puerto distinto de cero. La segunda buscaba el BND en todo el historial de conexiones del eco: aceptaba el puerto de un túnel anterior. |
| Decisión | Antes de cada CONNECT se anota cuántas conexiones vio el eco; después tiene que haber exactamente una más, igual al BND (IP y puerto). En el repo, `socks_test.c` compara el BND con la dirección que el eco ve al aceptar esa conexión. |
| Prueba que lo verifica | Proxy simulado (auditoría del 3b, revisión 3). `test_tunnel_with_real_bnd` y el mutante 4 del 3c. |
| Estado | Resuelto. |

## R-22 · Afirmaciones de la auditoría sin evidencia adjunta

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | Detectado en la auditoría del 3b (revisiones 1 y 2); se registra al empezar `tony/paso3/integracion` |
| Responsable | B (Tony); lo detectó la auditoría externa |
| Base y entorno | Auditorías del 3b y `resumen-paso.sh` r3 (fuera del repo). |
| Caso reproducible | (1) La auditoría afirmaba "sin descriptores abiertos" (`valgrind --track-fds=yes`), pero la corrida adjunta no usaba ese flag. (2) Afirmaba que un destino que no responde no retiene la conexión más de 20 s. (3) Con el campo nuevo de `connect.h`, la prueba no compilaba contra la base. |
| Resultado esperado | Que cada afirmación tenga su evidencia en el paquete, y que la discriminación funcione cuando el patch cambia un header. |
| Resultado obtenido | (1) La corrida con `--track-fds` era manual y no estaba adjunta. (2) 20 s es el presupuesto de los intentos; el cierre efectivo depende del barrido de `conn_tick()` (cada 250 ms) y de la respuesta. (3) El resumen r3 llevaba a la base solo el `.c` de la prueba; lo marcó como falla ("NO SE PUDO EJECUTAR"). |
| Decisión | `resumen-paso.sh` r4 corre valgrind con `--track-fds=yes` y falla si queda abierto un descriptor que creó el programa (los heredados no cuentan). Lleva a la base la prueba y los headers del patch, nunca sus `.c`. La afirmación de los 20 s se corrigió en la auditoría. |
| Prueba que lo verifica | `pruebas-de-los-scripts.sh` r4: una prueba que deja un socket abierto hace fallar el resumen r4 por "valgrind (descriptores)"; el r3 terminaba con 0. |
| Estado | Resuelto en los scripts (fuera del repo). |

## R-23 · Una rama que solo agrega pruebas no se puede discriminar contra su base

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 3, `tony/paso3/integracion` |
| Responsable | B (Tony) |
| Base y entorno | `3177d79` (paso 3b). Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | `socks_test.c` (pruebas de punta a punta) contra su base, con el criterio de discriminación (al menos una prueba falla en la base por su aserción). |
| Resultado esperado | Que la discriminación muestre que las pruebas detectan la falta de lo que prueban. |
| Resultado obtenido | Contra `3177d79` las 8 pruebas pasan: lo que prueban ya está en la base. El resumen exige F ≥ 1 y fallaría sin que haya un defecto. |
| Decisión | `resumen-paso.sh` r5 acepta `DISC_BASE`: el stage se sigue verificando contra la base, y la discriminación corre contra el commit anterior a lo que se prueba (`e3cf1e4`, sin `connect.c`). Además, los mutantes de `connect.c` y `handshake.c` muestran qué defectos detecta la suite a través del servidor real. |
| Prueba que lo verifica | Contra `e3cf1e4`: las 8 pruebas fallan con F. Los 7 mutantes del 3c se detectan según lo previsto. |
| Estado | Resuelto. |

## R-24 · El arnés de `socks_test.c` dejaba hilos vivos cuando un caso fallaba

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 3, `tony/paso3/integracion` (v2 del patch; la v1 no se commiteó) |
| Responsable | B (Tony); lo detectó la auditoría externa del 3c |
| Base y entorno | `3177d79`. Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | `paso3c-v2-falla-forzada.sh` (fuera del repo): compila la suite con la espera de cada cliente en 300 ms, para que los casos del destino lento la venzan con el cliente vivo, y la corre en un solo proceso (`CK_FORK=no`, como valgrind). |
| Resultado esperado | Una falla (F) en ese caso, y los demás casos corren sin que los afecte. |
| Resultado obtenido | En la v1, `client_wait` verificaba antes de `pthread_join`: la aserción cortaba el caso y el hilo del cliente seguía escribiendo en su `struct client`, que vivía en la pila del caso terminado. En 3 de 3 corridas el proceso abortó con "stack smashing detected" (código 134) en el sexto caso. Valgrind no lo ve: son escrituras en memoria de pila válida. Además, los hilos del eco eran detached y `teardown` no los esperaba, y si el caso fallaba antes de su final quedaban abiertos los dos sockets del destino lento. |
| Decisión | `client_wait` destraba el socket del cliente si no terminó (`shutdown`, bajo un mutex) y siempre hace `pthread_join` antes de verificar. `run_until` no verifica nada: registra si falló el selector y se verifica después de esperar. Los hilos del eco quedan registrados y `teardown` deja de aceptar, destraba sus sockets y los espera a todos. Los sockets del destino lento son del fixture y los cierra `teardown`. |
| Prueba que lo verifica | Con la misma falla forzada, la v2 termina con código 1 (una F) en 3 de 3 corridas, corre los 8 casos con un solo hilo vivo al empezar cada uno, y bajo valgrind no deja errores ni descriptores propios abiertos. |
| Estado | Resuelto. |

## R-25 · Una falla en la preparación de `socks_test.c` dejaba hilos y sockets

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 3, `tony/paso3/integracion` (v3 del patch; la v2 no se commiteó) |
| Responsable | B (Tony); lo detectó la auditoría externa del 3c (revisión 2) |
| Base y entorno | `3177d79`. Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | `paso3c-v3-fallas-forzadas.sh`, escenario 2: el tercer `setup()` falla después de tomar sus recursos; todo en un solo proceso (`CK_FORK=no`). |
| Resultado esperado | Que el caso falle y los siguientes empiecen limpios. |
| Resultado obtenido | Si `setup()` falla, check no llama a `teardown()`. En la v2, `setup()` arrancaba el hilo del eco antes de abrir los sockets del proxy y de la administración: tras la falla, el hilo seguía vivo y cada caso siguiente empezaba con 2 hilos. |
| Decisión | `setup()` anota cada recurso al tomarlo y ante cualquier falla llama a `release()`, que libera exactamente lo tomado, antes de la aserción. El hilo del eco arranca al final. `teardown()` usa la misma `release()`. |
| Prueba que lo verifica | Escenario 2: en la v3, un solo hilo al empezar cada caso, y valgrind sin errores ni descriptores propios al salir. |
| Estado | Resuelto. |

## R-26 · `socks_test.c` daba por cerrada una conexión que el proxy todavía no había aceptado

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 3, `tony/paso3/integracion` (v3 del patch) |
| Responsable | B (Tony); apareció al repetir la suite bajo valgrind |
| Base y entorno | `3177d79`. Ubuntu 24.04.5 LTS, gcc 13.3.0, valgrind 3.22.0. |
| Caso reproducible | `test_client_leaves_before_reply` bajo valgrind con `CK_FORK=no`: falló 1 vez en 12 corridas (`replies[0x06] == 0`). `paso3c-v3-fallas-forzadas.sh`, escenario 3, lo fuerza con una pausa de 200 ms entre arrancar el cliente y esperarlo. |
| Resultado esperado | Que la prueba espere a que el proxy procese la conexión del cliente. |
| Resultado obtenido | El cliente que se va termina enseguida; `run_until(no_conns)` miraba `conn_count() == 0` antes de atender un solo evento. Si el selector todavía no había aceptado la conexión, la cuenta daba 0 y la prueba seguía sin que el pedido se hubiera procesado. No era un defecto del servidor: con `OP_NOOP` el selector saca el fd de epoll y, en `CONNECTING`, no se ve el corte del cliente, como dice `contratos.md` §4. |
| Decisión | La espera exige que el proxy haya aceptado la conexión (`conns_total` aumentó) y que ya no quede ninguna abierta. |
| Prueba que lo verifica | Escenario 3: la v2 falla en `test_client_leaves_before_reply` en 3 de 3 corridas; la v3 pasa los 8 casos en las 3. |
| Estado | Resuelto. |

## R-27 · Los veredictos de las fallas forzadas no exigían que la falla hubiera ocurrido

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | Detectado en la auditoría del 3c (revisiones 2 y 3); se registra al empezar `tony/paso4/auth-parser` |
| Responsable | B (Tony); lo detectó la auditoría externa |
| Base y entorno | `paso3c-v2-falla-forzada.sh` y `paso3c-v3-fallas-forzadas.sh` (fuera del repo). Ubuntu 24.04.5 LTS (gcc 13) y WSL (gcc 15). |
| Caso reproducible | (1) La v1 de la prueba, con la falla forzada, en WSL. (2) Una copia del script que inyecta la falla del `setup()` en un caso que no existe (control negativo). |
| Resultado esperado | Que cada veredicto distinga "el defecto se manifestó" de "no pasó nada". |
| Resultado obtenido | (1) El primer script exigía el código 134 (`SIGABRT`); en WSL la v1 murió con 139 (`SIGSEGV`), y en otra corrida no murió: un caso empezó con 2 hilos. Los tres son el mismo defecto. (2) El veredicto de la v3 en el escenario 2 solo exigía un hilo por caso: también pasaba si la falla no ocurría. |
| Decisión | Cada veredicto describe el defecto y no un síntoma (la v1: muere por una señal o un caso empieza con más de un hilo), y exige que la falla forzada haya ocurrido (código, una sola F, ninguna E y el mensaje de la falla). Cada criterio nuevo se prueba con un control negativo. |
| Prueba que lo verifica | Control negativo: sin la falla, el veredicto de la v3 da `no` en las 3 corridas. Corrida normal: `RESULTADO: OK`. |
| Estado | Resuelto en los scripts (fuera del repo). |

## R-28 · Dos pruebas del parser de autenticación no detectaban defectos posibles

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 4, `tony/paso4/auth-parser` (v1 del patch; la corrigió la v2, `d82cf59`). Se registra al empezar `tony/paso4/auth-dns`: debió quedar en su rama. |
| Responsable | B (Tony); lo detectó la auditoría externa del 4a |
| Base y entorno | `5784bc7`. Ubuntu 24.04.5 LTS, gcc 13.3.0, check 0.15.2. |
| Caso reproducible | Con `test/unit/auth_test.c` de la v1: (1) un `auth_marshall` que escribe `VER` antes de verificar que hay 2 bytes libres; (2) un `auth.c` que guarda cada byte del nombre sin el bit alto. Son los mutantes 9 y 10 de la v2. |
| Resultado esperado | Que alguna prueba falle con cada uno. |
| Resultado obtenido | Pasaban las 14 pruebas. (1) `test_marshall_needs_room` solo miraba los bytes ya publicados: no veía una escritura en el único byte libre si el índice no avanzaba. (2) Las credenciales binarias tenían bytes cero, pero ninguno con el bit alto. |
| Decisión | `test_marshall_needs_room` llena el byte libre con un centinela (`0xCC`) y verifica que sigue ahí después del `false`. `test_zero_bytes_are_kept` agrega `0x80` y `0xFF` al nombre y a la contraseña. Cada prueba nueva se acompaña con un mutante que la v1 no detecta. |
| Prueba que lo verifica | Mutantes 9 y 10 de la v2: los detecta la v2 (F en la aserción del objetivo) y con la v1 pasaban las 14. |
| Estado | Resuelto. |

## R-29 · Un nombre con un byte cero aparece cortado en `access.log`

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 4, `tony/paso4/auth-dns` (autenticación en el handshake, v2 del patch) |
| Responsable | B (Tony); la auditoría externa del 4b lo marcó como incumplimiento de `contratos.md` §8 |
| Base y entorno | `d82cf59`. Ubuntu 24.04.5 LTS, gcc 13.3.0, check 0.15.2. |
| Caso reproducible | `01 05 'j' 'u' 00 'a' 'n' 06 "s3cr3t"` (`test_auth_name_with_zero_byte` en `handshake_test.c`). |
| Resultado esperado | Que la línea `AUTH_FAIL` muestre el nombre que se intentó, con el cero escapado (`ju\x00an`), como pide `contratos.md` §8. |
| Resultado obtenido | Se registra `ju`. El parser guarda el nombre con su largo, pero `c->username` (`conn.h`) y `access_info.user` (`access_log.h`) son cadenas terminadas en cero: el escapado del registro nunca ve lo que sigue. La autenticación no se ve afectada: `users_check` compara con el largo y un nombre así nunca es un usuario (decisión 18). Consecuencia: `juan\0x` deja una línea `AUTH_FAIL` con `juan`, indistinguible de una contraseña equivocada de `juan`. |
| Decisión | Queda pendiente para no frenar el Hito 2. Camino elegido, a acordar con C (Mats): `struct access_info` suma `user_len` (0 = `user` es una cadena, como hoy), `log_buffer` suma un escape con largo y `access_log.c` lo usa para `user`. En `AUTH_FAIL`, `handshake.c` pasa el nombre y el largo que dejó el parser. `struct conn` no cambia (sin cambios para A): es el único flujo con un nombre arbitrario de la red; en `CONNECT` y `CLOSE` el nombre ya pasó `users_check` y es ASCII imprimible (decisión 18). Descartados: guardar el largo también en `struct conn` (no hace falta) y escapar al copiar (`c->username` necesitaría hasta 4 × 255 bytes y el registro volvería a escapar la barra). |
| Prueba que lo verifica | `test_auth_name_with_zero_byte`: la respuesta es `01 01`, se cuenta la falla y hay una línea `AUTH_FAIL`; el nombre no se verifica, para no fijar el resultado cortado. Al resolverlo, la prueba tiene que exigir `ju\x00an`. Criterio de cierre (auditoría del 4b, revisión 2): verificar el campo completo, incluido un nombre que empieza con un byte cero; hoy ese caso es peor, porque `conn_access_info` lo toma por vacío y registra `-`, como un anónimo. |
| Estado | Resuelto el 2026-12-06 con el camino elegido: `access_info.user_len`, `log_buffer_escape_len` y `log_buffer_put_escaped_len`, y `handshake.c` pasa el nombre y el largo del parser. `test_auth_name_with_zero_byte` exige `ju\x00an` y `test_auth_name_starts_with_zero_byte` exige `\x00abc` (antes salía `-`). |

## R-30 · Una falla en la preparación de `handshake_test.c` dejaba el registro abierto

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 4, `tony/paso4/auth-dns` (v1 del 4b; lo corrige la v2) |
| Responsable | B (Tony); lo detectó la auditoría externa del 4b |
| Base y entorno | `d82cf59`. Ubuntu 24.04.5 LTS, gcc 13.3.0, check 0.15.2, valgrind 3.22.0. |
| Caso reproducible | `paso4b-v2-falla-forzada.sh` (fuera del repo): falla la tercera llamada a `users_add`, que ocurre en el `setup()` del tercer caso del fixture `saludo` (check lo informa como `saludo:checked_setup`), todo en un proceso (`CK_FORK=no`) y bajo valgrind con `--track-fds`. Corregido en el 4c: la v1 de esta entrada decía "el tercer caso de `autenticación`" (auditoría del 4b, revisión 2). |
| Resultado esperado | Que el caso falle y no quede nada abierto: ni el archivo temporal, ni su descriptor, ni la tabla de usuarios. |
| Resultado obtenido | Si `setup()` falla, check no llama a `teardown()`. La v1 verificaba con `ck_assert` después de abrir el registro y crear la tabla: quedaban el archivo en `/tmp`, su descriptor y la memoria de `users`. Es el mismo defecto que R-25 en `socks_test.c`. Para `access_log_init` ya estaba desde el 3a (`e3cf1e4`: quedaba el temporal); el 4b lo amplió al registro abierto y a la tabla de usuarios. |
| Decisión | El patrón de R-25: `setup()` anota cada recurso al tomarlo y, ante una falla, `release()` libera exactamente eso antes de la aserción (`SETUP_CHECK`). `teardown()` usa la misma `release()`. |
| Prueba que lo verifica | `paso4b-v2-falla-forzada.sh`: con la v1, valgrind informa el descriptor del registro y bytes en uso, y queda el temporal; con la v2, ninguno de los tres. |
| Estado | Resuelto. |

## R-31 · `verificacion-extra.sh` aceptaba variantes con casos de `EXTRA` caídos o sin terminar

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | Detectado en la auditoría del 4b (revisiones 1 y 2); se registra al empezar el 4c en `tony/paso4/auth-dns` |
| Responsable | B (Tony); lo detectó la auditoría externa |
| Base y entorno | `verificacion-extra.sh` r3 y r4 (fuera del repo). Ubuntu 24.04.5 LTS, gcc 13.3.0. |
| Caso reproducible | (1) Un mutante con la aserción esperada y un `EXTRA` que además informa `CAIDA <caso>`. (2) Un mutante con todas las aserciones unitarias esperadas y un `EXTRA` que termina con error antes de informar nada (sin resumen de check y sin `CAIDA`). |
| Resultado esperado | Que la variante no cuente como detectada: una caída o una corrida incompleta no son una aserción. |
| Resultado obtenido | (1) La r3 solo miraba las líneas `FALLA`: aceptaba la variante. (2) La r4 ya rechazaba `CAIDA`, pero un `EXTRA` que no llegaba a informar nada pasaba si el mutante solo esperaba fallas unitarias. Las corridas entregadas no tenían ninguno de los dos casos. |
| Decisión | r4: una `CAIDA`, con el original o con un mutante, es un problema. r5: `EXTRA` tiene que terminar con la línea `EXTRA-COMPLETO`; sin ella la corrida es incompleta y la variante, también con el original, es un problema. `socks-extra.sh` la escribe solo si el binario terminó con el resumen de check. |
| Prueba que lo verifica | Controles negativos de la entrega del 4c: con (1), la r3 acepta y la r4 rechaza; con (2), la r4 acepta y la r5 rechaza. |
| Estado | Resuelto en los scripts (fuera del repo). |

## R-32 · Con el pool andando, el stub de `resolve_done` no retiraba el job

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 4, `tony/paso4/auth-dns` (paso 4c) |
| Responsable | B (Tony) |
| Base y entorno | `b6f56d6`. No depende del entorno. |
| Caso reproducible | Un pedido con FQDN cuando `resolver_submit` ya funciona: el aviso llega a `conn_block`, que en `RESOLVING` llama a `resolve_done`. |
| Resultado esperado | Que el job se retire (`resolver.h`, regla 4), la lista se libere y el cliente reciba una respuesta. |
| Resultado obtenido | El stub del 3a retornaba `CONN_ERROR` sin llamar a `resolver_take`: quedaban el job y su lista sin liberar, y la conexión se cerraba sin respuesta. No se veía porque el stub del resolver rechazaba todo pedido. |
| Decisión | Hasta el paso 4d, `resolve_done` retira el job (deja `dns_job` en `NULL`), libera la lista y responde `0x01`, como un pool sin iniciar (decisión 14). |
| Prueba que lo verifica | `test_resolve_done_takes_job` (`handshake_test.c`, con un selector y un pool reales) y `test_fqdn_goes_through_resolver` (`socks_test.c`); valgrind y ASan sin fugas. |
| Estado | Resuelto (transitorio hasta el 4d). |

## R-33 · Después de `pthread_join`, el hilo puede seguir listado en `/proc/self/task`

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 4, `tony/paso4/auth-dns` (paso 4c, al escribir `resolver_test.c`) |
| Responsable | B (Tony) |
| Base y entorno | `b6f56d6`. Ubuntu 24.04.5 LTS, glibc 2.39, kernel 6.18. |
| Caso reproducible | `resolver_init(2, 4)`, `resolver_destroy()` y enseguida contar las entradas de `/proc/self/task`. |
| Resultado esperado | Que, si `resolver_destroy` esperó a los hilos, la cuenta vuelva a la base al retornar. |
| Resultado obtenido | A veces había un hilo de más. `pthread_join` retorna cuando el kernel avisa que el hilo terminó (borra su tid), y la entrada de `/proc` puede desaparecer un instante después. Contar hilos no distingue un `join` de un `detach`. |
| Decisión | La prueba cuenta las llamadas a `pthread_join` y `pthread_detach` (funciones de juguete) para saber qué hizo `resolver_destroy`, y usa `/proc/self/task` solo esperando, con plazo, a que la cuenta llegue al valor final. |
| Prueba que lo verifica | `test_workers_and_destroy_joins_idle`, `test_destroy_frees_pending`, `test_destroy_crossing` y `test_reinit`: 20 corridas seguidas sin fallas. |
| Estado | Resuelto. |

## R-34 · Una espera de `resolver_test.c` pasaba por el vencimiento de su plazo

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 4, `tony/paso4/auth-dns` (v1 del 4c; lo corrige la v2) |
| Responsable | B (Tony); lo detectó la auditoría externa del 4c |
| Base y entorno | `b6f56d6`. Ubuntu 24.04.5 LTS, gcc 13.3.0, check 0.15.2. |
| Caso reproducible | `paso4c-v2-espera-sin-aviso.sh` (fuera del repo): corre `resolver_test` con la prueba de la v1, con la v2 sin el aviso que faltaba y con la v2, y mide cuánto tarda. |
| Resultado esperado | Que `test_destroy_during_notify_retry` vea `notify_calls >= 3` apenas ocurre, y que el plazo de 5 s solo sirva para detectar un cuelgue. |
| Resultado obtenido | El `selector_notify_block` de juguete contaba el intento sin avisar con `fk_cond` cuando respondía `SELECTOR_ENOMEM`. La prueba, que ya esperaba, recién volvía a mirar el contador al vencer el plazo: pasaba igual, 5 s después (la suite tardaba 5,7 s en vez de 0,7 s). Un plazo que alcanza no prueba la sincronización. |
| Decisión | Toda función de juguete avisa con `fk_cond` en cada cambio de su estado. `ASSERT_FK` falla si vence el plazo, aunque la condición se cumpla al final ("se cumplió sin aviso"): un aviso que falte ya no se disimula. |
| Prueba que lo verifica | El script: la v1 pasa en ~5,7 s; la v2 sin el aviso falla con "se cumplió sin aviso"; la v2 pasa en ~0,7 s. |
| Estado | Resuelto. |

## R-35 · Qué devuelve el `getaddrinfo` de glibc ante cada respuesta del DNS (remite a R-08)

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 4, `tony/paso4/auth-dns` (paso 4d) |
| Responsable | B (Tony) |
| Base y entorno | `12796f3`. Ubuntu 24.04.5 LTS, glibc 2.39. |
| Caso reproducible | `paso4d-dns-controlado.sh` (fuera del repo): en `unshare -rn --mount`, un `resolv.conf` propio apunta a un DNS mínimo en 127.0.0.1. `getaddrinfo` con las opciones del resolver (`AF_UNSPEC`, `SOCK_STREAM`, `IPPROTO_TCP`, `AI_NUMERICSERV`), y después los mismos nombres por SOCKS a `socks5d`. |
| Resultado esperado | Saber qué `EAI_*` llega a `reply_from_gai` en cada caso, para cerrar la propuesta de R-08. |
| Resultado obtenido | `NXDOMAIN` → `EAI_NONAME` (−2) → `0x04`. `NOERROR` sin registros A ni AAAA → **`EAI_NODATA` (−5)** → `0x01` (cae en `default`, porque sin `_GNU_SOURCE` la constante no está definida). Sin servidor DNS → `EAI_AGAIN` (−3) → `0x01`, en menos de 1 ms: en loopback el puerto cerrado responde enseguida, así que terminó la resolución y no venció el plazo del proxy (`dns_timeout_ms`, 10 s). Las cuatro respuestas de `socks5d` coinciden con la tabla. |
| Decisión | Se mantiene `EAI_NODATA` → `0x01` hasta que el grupo decida (R-08 propone `0x04`: el nombre existe pero no tiene direcciones). `socks_test.c` inyecta `EAI_NODATA` con su valor de glibc y exige `0x01`. |
| Prueba que lo verifica | `paso4d-dns-controlado.sh` r2 (`RESULTADO: OK`); `test_dns_errors` en `socks_test.c`. La r1 del script admitía falsos positivos (auditoría del 4d): tomaba el código de una respuesta incompleta (`05 04` y EOF) y aceptaba "sin servidor" aunque respondiera al vencer el plazo. La r2 exige una respuesta SOCKS completa y bien formada, y falla si "sin servidor" responde a partir de `dns_timeout_ms`; sus controles negativos lo muestran. |
| Estado | Resuelto el 2026-12-06: el grupo eligió `0x04`. `reply.c` define `_GNU_SOURCE` para nombrar `EAI_NODATA`; `test_gai_nodata` y `test_dns_errors` exigen `0x04`. |

## R-36 · `socks-extra.sh` aceptaba una corrida que moría después del resumen, y la receta dependía de la rama

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | Detectado en la auditoría del 4c (revisión 1); se registra al empezar el 4d en `tony/paso4/auth-dns` |
| Responsable | B (Tony); lo detectó la auditoría externa |
| Base y entorno | `socks-extra.sh` r3 y la receta del §4 de la auditoría del 4c v1 (fuera del repo). |
| Caso reproducible | (1) Un mutante que además hace `abort()` en `socks_test.c` después de imprimir el resumen. (2) Repetir la auditoría con `git switch` y `git pull` cuando la rama ya avanzó. |
| Resultado esperado | (1) Que la corrida no cuente como completa. (2) Que la receta reproduzca exactamente lo entregado. |
| Resultado obtenido | (1) La r3 escribía `EXTRA-COMPLETO` con solo ver el resumen: `verificacion-extra.sh` aceptaba la variante (código 134). (2) `git pull` podía dejar la copia varios commits después de la base. |
| Decisión | (1) `socks-extra.sh` r4: el marcador sale solo si el resumen, las líneas `FALLA`/`CAIDA` y el código de salida son coherentes (amplía R-31). (2) Las recetas de las auditorías parten de un `git worktree` fijado a la base; la integración en la rama va aparte. |
| Prueba que lo verifica | `control-negativo-socks-extra/` de la entrega del 4c v2: la r3 acepta, la r4 rechaza. |
| Estado | Resuelto en los scripts y en las auditorías (fuera del repo). |

## R-37 · Las ramas IPv6 de las pruebas dependen del kernel del entorno (remite a R-19)

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 4, `tony/paso4/auth-dns` (paso 4d) |
| Responsable | B (Tony) |
| Base y entorno | `12796f3`. Contenedor de verificación: kernel 6.18 sin IPv6 (`socket(AF_INET6)` da `EAFNOSUPPORT`, también en un espacio de red nuevo). WSL de Tony: con IPv6. |
| Caso reproducible | `test_fqdn_mixed_list` y `test_ipv6_literal` en `socks_test.c`. |
| Resultado esperado | Que las pruebas de IPv6 corran en los dos entornos sin dar falsos resultados. |
| Resultado obtenido | En el contenedor, la candidata IPv6 de la lista mixta falla en `socket()` y nunca llega a `connect()`, y no hay `::1` para un eco IPv6. Una prueba que exigiera el `connect()` IPv6, o un túnel por `::1`, fallaría por el entorno y no por el proxy. |
| Decisión | La lista mixta acepta las dos ramas (el fallo en `socket()` o en el `connect()` marcado) y exige en las dos que IPv6 se considere primero y que IPv4 complete el túnel; informa por `stderr` qué rama recorrió. Otra prueba simula la falta de sockets IPv6 para recorrer siempre esa rama. El IPv6 literal exitoso se omite explícitamente ("OMITIDA") solo si falta IPv6: `socket(AF_INET6)` da `EAFNOSUPPORT` o `bind` a `::1` da `EADDRNOTAVAIL`; cualquier otro error es una falla (v2, auditoría del 4d: la v1 omitía ante cualquier error). La rama del `connect()` marcado y el IPv6 literal se verifican en WSL. |
| Prueba que lo verifica | `test_fqdn_mixed_list`, `test_fqdn_mixed_list_without_ipv6_sockets`, `test_ipv6_literal`; `paso4d-v2-omision-ipv6.sh` (con `EMFILE` falla; con `EAFNOSUPPORT` se omite). En WSL (v1, según Tony): "lista mixta: falló el connect() IPv6 marcado", la simulada "falló socket(AF_INET6)", ninguna omisión y 17/17. |
| Estado | Resuelto en las pruebas; las ramas IPv6 reales se verifican en WSL. |

## R-38 · Un aviso del DNS con el plazo vencido podía iniciar una conexión

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 4, `tony/paso4/auth-dns` (v1 del 4d; lo corrige la v2) |
| Responsable | B (Tony); lo detectó la auditoría externa del 4d |
| Base y entorno | `12796f3`. No depende del entorno. |
| Caso reproducible | `test_dns_result_after_deadline_before_tick` en `socks_test.c`: con `dns_timeout_ms` en 1000, el DNS de juguete se suelta 1200 ms después de que el pool entró en `getaddrinfo`, y el proxy corre solo `selector_select` (sin `conn_tick`) hasta que el cliente termina. |
| Resultado esperado | Que un resultado que llega vencido no se use: 0x01, la lista liberada y ningún intento hacia el origen. |
| Resultado obtenido | En cada vuelta, `main.c` corre `selector_select` antes que `conn_tick`. Si el aviso llega con el plazo vencido pero antes del barrido, la conexión sigue en `CONN_RESOLVING`, `conn_block` llama a `resolve_done` y la v1 conectaba: el cliente recibía 0x00 y un túnel después del plazo. |
| Decisión | `resolve_done` retira el job y, si `c->deadline` ya pasó, libera la lista y responde como `resolve_timeout` (0x01) sin considerar ninguna candidata. Es el mismo criterio de `connect_ready` con el plazo de un intento (R-20). |
| Prueba que lo verifica | La de punta a punta y `test_resolve_done_after_deadline` (`handshake_test.c`): con la comprobación quitada, las dos fallan (0x00 en vez de 0x01; la lista queda en `connect_ctx`). |
| Estado | Resuelto. |

## R-39 · La evidencia de una versión se citaba desde otra, y los clientes de los scripts leían de una vez

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | Detectado en la auditoría del 4d (revisión 2); se registra al empezar `tony/paso5/integracion` |
| Responsable | B (Tony); lo detectó la auditoría externa |
| Base y entorno | Auditoría del 4d v2 y `paso4d-dns-controlado.sh` r2 (fuera del repo). |
| Caso reproducible | (1) La auditoría del 4d v2 citaba la corrida de IPv6 de la v1. (2) El cliente del script leía el saludo, la autenticación y el eco con un solo `recv`. |
| Resultado esperado | (1) Que la evidencia corresponda a la versión que se audita. (2) Que una respuesta partida en varios segmentos se lea igual. |
| Resultado obtenido | (1) La corrida de la v1 no prueba la v2, aunque el cambio no tocara IPv6. (2) Un saludo o un eco partidos daban un falso fallo. |
| Decisión | (1) Cada auditoría adjunta la evidencia de su propia versión, con el hash del patch y el árbol verificado en el paquete; lo que viene de otra versión se marca como tal. (2) Todo cliente de prueba lee largos exactos (`recv_exact`), también en `socks_check.py`. |
| Prueba que lo verifica | (1) Revisión 3 de la auditoría del 4d con el paquete de WSL de la v2. (2) Control con un proxy falso que responde de a un byte: `00 si`. |
| Estado | Resuelto (proceso y scripts). |

## R-40 · `curl` iba directo al origen por el `NO_PROXY` del entorno

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 5, `tony/paso5/integracion` |
| Responsable | B (Tony) |
| Base y entorno | `e05e771`. Contenedor de verificación con `NO_PROXY=localhost,127.0.0.1,...`; curl 8.5. |
| Caso reproducible | `curl --socks5-hostname juan:clave@127.0.0.1:1080 http://127.0.0.1:8000/` con `NO_PROXY` o `no_proxy` que incluya `127.0.0.1`. |
| Resultado esperado | Que el pedido pase por el proxy y deje `CONNECT` y `CLOSE` en `access.log`. |
| Resultado obtenido | curl respondió 200, pero `access.log` quedó vacío: con un destino incluido en `NO_PROXY`, curl no usa el proxy, tampoco uno SOCKS pasado con `--socks5-hostname`. Un ejemplo funcional así "pasa" sin haber pasado por el proxy. |
| Decisión | La prueba corre curl con `--noproxy ""` y sin `NO_PROXY`, `no_proxy` ni `ALL_PROXY` en el entorno, y exige el par `CONNECT`/`CLOSE` en el registro. Va al informe (ejemplos con curl): sin eso, una demo puede no estar usando el proxy. |
| Prueba que lo verifica | El caso `[curl]` de `socks_check.py`: fuera del espacio aislado (con el `NO_PROXY` del contenedor) pasa y el registro tiene el par. |
| Estado | Resuelto. |

## R-41 · La barrera de la carga se abría sin confirmar los N ecos

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 5 (publicado en `457870a`); lo corrige el paso 5 v2 sobre `santi/carga-y-entrega` |
| Responsable | B (Tony); lo detectó la auditoría externa del paso 5 |
| Base y entorno | `366ba28`. No depende del entorno. |
| Caso reproducible | `control-barrera.py` (fuera del repo): una administración falsa informa N túneles desde el principio y un servidor SOCKS falso retiene el eco de los últimos 5 clientes hasta ver un EOF. |
| Resultado esperado | Que la barrera se abra solo cuando los N túneles estaban abiertos y habían llevado datos a la vez. |
| Resultado obtenido | `load()` abría la barrera con `tunnels_current == N` y comprobaba `echoed == N` después: los ecos podían llegar con la barrera ya abierta y otros clientes cerrando, y el caso pasaba igual. |
| Decisión | La barrera se abre solo con `tunnels_current == N` y `echoed == N` a la vez; los dos contadores y los descriptores se guardan antes de liberar a nadie. Si vence el plazo o falla un cliente, la barrera no se abre: se cancelan los pendientes y se espera que terminen. |
| Prueba que lo verifica | `control-barrera.py` con 500 clientes: con la v1, "barrera abierta antes de los 500 ecos: sí"; con la v2, "no". Contra el binario, un proxy que no reenvía con más de 250 túneles abiertos hace fallar `[carga]` ("la barrera no se abrió"). |
| Estado | Resuelto. |

## R-42 · El éxito de un túnel no comprobaba el valor de BND ni el destino del registro

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 5 (publicado en `457870a`); lo corrige el paso 5 v2 |
| Responsable | B (Tony); lo detectó la auditoría externa del paso 5 |
| Base y entorno | `366ba28`. No depende del entorno. |
| Caso reproducible | Un proxy que responde éxito con `BND=0.0.0.0:0` (mismo ATYP y largo), o que escribe otro destino en la columna 7 de `access.log`. |
| Resultado esperado | Que BND sea la dirección local del socket del proxy hacia el origen (RFC 1928 §6, decisión 14) y que la columna 7 sea el destino al que se conectó. |
| Resultado obtenido | Los casos de túnel comprobaban solo el ATYP de BND e imprimían la columna 7 sin compararla; la carga no miraba BND. Los dos proxies pasaban. |
| Decisión | El eco de prueba anota el extremo de cada conexión que acepta. En cada caso de túnel, BND tiene que ser esa conexión y la columna 7 de `CONNECT` y de `CLOSE` tiene que ser `ip:puerto` o `[ip]:puerto` del eco. En la carga, los N BND tienen que ser distintos e iguales al conjunto de conexiones que el eco aceptó en esa corrida. |
| Prueba que lo verifica | Mutante 13 (BND en cero): la v1 pasa; la v2 falla `[ipv4]`, `[fqdn]` y `[carga]`. Mutante 14 (columna 7): la v1 pasa; la v2 falla `[ipv4]` y `[fqdn]`, con los dos eventos en el mensaje. Con IPv6, también `[ipv6]` y `[fqdn6]`. |
| Estado | Resuelto. |

## R-43 · Una salida incompleta de valgrind daba verde

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 5 (publicado en `457870a`); lo corrige el paso 5 v2 |
| Responsable | B (Tony); lo detectó la auditoría externa del paso 5 |
| Base y entorno | `366ba28`. No depende del entorno. |
| Caso reproducible | `SOCKS_TEST_WRAPPER="sh valgrind-falso.sh"`: un envoltorio que imprime solo `ERROR SUMMARY: 0 errors` y hace `exec` del proxy (mismo PID, mismo SIGTERM y mismo código de salida). |
| Resultado esperado | Que, bajo valgrind, falte cualquiera de los tres informes (errores, memoria en uso, descriptores) sea una falla. |
| Resultado obtenido | `check_diagnostics` exigía `ERROR SUMMARY`, pero `in use at exit` y `FILE DESCRIPTORS` se comprobaban solo si aparecían: la corrida daba verde. |
| Decisión | Con `--wrapper`, los tres informes son obligatorios; si falta uno, falla su caso (`vg-errores`, `vg-bytes` o `vg-fds`) con el motivo. |
| Prueba que lo verifica | Con el envoltorio falso, la v1 da 0 fallas y la v2 falla exactamente `[vg-bytes]` y `[vg-fds]`; `[sigterm]` pasa. |
| Estado | Resuelto. |

## R-44 · El lanzador podía dejar el proxy vivo y no borraba los temporales

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 5 (publicado en `457870a`); lo corrige el paso 5 v2 |
| Responsable | B (Tony); lo detectó la auditoría externa del paso 5 |
| Base y entorno | `366ba28`. No depende del entorno. |
| Caso reproducible | `SOCKS_TEST_WRAPPER="sh no-escucha.sh"`: el proceso arranca pero nunca abre el puerto. Y cualquier corrida, con `TMPDIR` en una carpeta vacía. |
| Resultado esperado | Que, si el arranque falla, el proceso termine y se espere; que no queden temporales; que `socks5d.err` se conserve con `--keep` también en ese caso. |
| Resultado obtenido | Si `Proxy.__init__` fallaba, quien llamaba no recibía el objeto y nunca se llamaba a `stop()`: el proceso quedaba vivo. `work`, `webdir` y el `resolv.conf` temporal del lanzador quedaban siempre, también en corridas exitosas. El plazo de arranque era fijo (60 s). |
| Decisión | `Proxy` termina y espera al proceso antes de propagar una falla de arranque, y cierra `socks5d.err`. `main()` borra `work` y `webdir` al final, después de copiar lo de `--keep`. `socks_test.sh` crea el `resolv.conf` con prefijo propio y lo borra apenas lo monta (el montaje conserva el archivo). Plazo de arranque: `--start-timeout` (60 por defecto en `Proxy` y en el script; `SOCKS_TEST_START_TIMEOUT` en el lanzador). |
| Prueba que lo verifica | Con `no-escucha.sh`: la v1 deja el proceso vivo y 3 temporales; la v2 falla `[arranque]` a los 3 s, sin proceso vivo, sin temporales y con `socks5d.err` en `--keep`. Una corrida normal con `TMPDIR` vacío termina con la carpeta vacía. |
| Estado | Resuelto. |

## R-45 · El control de discriminación del paso 5 apuntaba a una rama que se movió, y el cierre no exigía IPv6

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | Detectado en la auditoría del paso 5; se registra al empezar el paso 5 v2 (remite a R-36) |
| Responsable | B (Tony); lo detectó la auditoría externa |
| Base y entorno | Receta de la auditoría del paso 5 v1. |
| Caso reproducible | `DISC_BASE=origin/main`: con el paso 5 integrado, `origin/main` ya no es el proxy con stubs contra el que se demostró la discriminación. |
| Resultado esperado | Que la receta reproduzca la misma comparación en cualquier momento, y que el cierre cubra los casos IPv6. |
| Resultado obtenido | La receta dependía de dónde estuviera `main`; las tres corridas de la evidencia omitieron `[ipv6]` y `[fqdn6]`. |
| Decisión | El control histórico con stubs se fija a `b2dca07` (`main` antes del merge del paso 5). El cierre de una auditoría registra el SHA de la rama de entrega y adjunta una corrida con `[ipv6]` y `[fqdn6]` en verde. |
| Prueba que lo verifica | Receta de la auditoría del paso 5 v2. |
| Estado | Resuelto (proceso); la corrida con IPv6 queda a cargo de Tony en WSL. |

## R-46 · Con `CFLAGS=-O2`, el binario no deja constancia de cómo se compiló

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 6a, `santi/carga-y-entrega` (la v1 y la v2 del patch salían de otras bases) |
| Responsable | B (Tony) |
| Base y entorno | `457870a`. gcc 13.3.0, binutils (`readelf`). |
| Caso reproducible | `make clean && make CFLAGS=-O2`, y después `readelf --debug-dump=info bin/socks5d \| grep DW_AT_producer`. |
| Resultado esperado | Poder verificar, junto a cada medición, que el proxy se compiló con `-O2` y sin sanitizadores (`pruebas-de-carga.md` §3). |
| Resultado obtenido | `CFLAGS=-O2` reemplaza el `-g -O0` del Makefile, y sin `-g` no hay información de depuración: no queda registro de los flags. Una medición con `-O0` por error no se distinguiría. |
| Decisión | Medir con `make CFLAGS="-O2 -g"`: `-g` no cambia el código generado y deja los flags en `DW_AT_producer`. `escenarios.py` los guarda en el JSON, se niega a medir si encuentra `-O0` u otro nivel, o un binario con ASan, y avisa si no hay constancia. |
| Prueba que lo verifica | La corrida de evidencia del 6a registra `GNU C11 13.3.0 ... -g -O2 -std=c11 ...`. |
| Estado | Resuelto (en los escenarios 5 y 6; vale también para JMeter). |

## R-47 · Los escenarios 5 y 6 corren en un espacio de red, no en tres como dice el diseño

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-03 |
| Paso y rama | 6a, `santi/carga-y-entrega` (la v1 y la v2 del patch salían de otras bases) |
| Responsable | B (Tony); aprobado por Tony al aprobar el plan del 6a |
| Base y entorno | `pruebas-de-carga.md` §3. |
| Caso reproducible | El diseño pide tres *network namespaces* (generador, proxy y origen) y `tc netem`; eso requiere root (`ip netns`). |
| Resultado esperado | Un entorno de medición reproducible por cualquiera del grupo. |
| Resultado obtenido | Con `unshare -rn --mount` (sin root) hay un único espacio con loopback. |
| Decisión | Los escenarios 5 y 6 usan un espacio: miden el aislamiento entre túneles dentro del proxy (memoria acotada con clientes que no leen; el selector no se bloquea por el DNS), no la red, y así los corre cualquiera sin root. Los escenarios de JMeter usan los tres espacios y `netem` que arma `test/stress/netns.sh` (Santi, rama `santi/carga-y-entrega`). Documentado en `test/stress/README.md` y en `escenarios.sh`. |
| Prueba que lo verifica | Los controles negativos: buffers 64 veces más grandes hacen fallar el 5 (53 MiB contra un límite de 21,5 MiB); un `getaddrinfo` dentro del selector hace fallar el 6 (50 de 50 clientes de eco con error). |
| Estado | Resuelto (diferencia documentada). |

## R-48 · La barrera de la carga podía abrirse fuera de plazo

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 5 v2 (sin publicar); lo corrige el paso 5 v3 sobre `santi/carga-y-entrega` |
| Responsable | B (Tony); lo detectó la auditoría externa del paso 5 v2 |
| Base y entorno | `366ba28` + paso 5 v2. No depende del entorno. |
| Caso reproducible | `control-barrera.py <socks_check.py> plazo`: una administración falsa tarda 4 s en responder `METRICS` (con N túneles y N ecos) y el plazo de la carga es 3 s. |
| Resultado esperado | Que la barrera no se abra después del plazo de la carga. |
| Resultado obtenido | `load()` miraba el reloj antes de pedir `METRICS` y abría con la respuesta, sin volver a mirarlo: con la v2, la barrera se abrió a los 4 s. |
| Decisión | Cada `METRICS` se acota al tiempo que queda (`Proxy.metrics(timeout=…)`, que vence como `subprocess.run`), y el plazo se vuelve a mirar antes de liberar a nadie. Si vence, la barrera no se abre y el caso informa "la barrera no se abrió en N s". |
| Prueba que lo verifica | `control-barrera.py … plazo`: con la v1 y la v2, "barrera abierta fuera de plazo: sí"; con la v3, "no" (`load()` termina a los 3 s). |
| Estado | Resuelto. |

## R-49 · El arranque se daba por bueno con la administración caída, y la comparación salía con 0 aunque fallara

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 5 v2 (sin publicar); lo corrige el paso 5 v3 |
| Responsable | B (Tony); lo detectó la auditoría externa del paso 5 v2 |
| Base y entorno | `366ba28` + paso 5 v2; `paso5-v2-comparacion.sh` r1 (fuera del repo). |
| Caso reproducible | `SOCKS_TEST_WRAPPER="sh admin-caida.sh"`: el proxy corre con la administración en un puerto efímero (`-P 0`); el puerto SOCKS acepta, pero `bin/client` sale con error y sin métricas. Y `paso5-v2-comparacion.sh` con un control que no se cumple. |
| Resultado esperado | Que `Proxy` declare el arranque solo con una respuesta real de `METRICS`, dentro de `start_timeout`; que un script de verificación salga con un código distinto de 0 si su veredicto es `FALLA`. |
| Resultado obtenido | `Proxy` llamaba a `admin("METRICS")` sin mirar la respuesta: con la administración caída retornaba con éxito, y las fallas aparecían después, en otros casos. `paso5-v2-comparacion.sh` imprimía `RESULTADO: FALLA` y salía con 0. |
| Decisión | El arranque exige que `metrics()` devuelva métricas, con la consulta acotada al plazo de arranque; si no, `[arranque]` falla con el último error y el proceso se termina (R-44). La comparación r2 sale con 1 si el veredicto es `FALLA`, y con 2 si no pudo empezar. |
| Prueba que lo verifica | Con `admin-caida.sh`: la v2 no falla `[arranque]`; la v3 falla solo `[arranque]` a los 3 s, sin procesos vivos. `paso5-v3-comparacion.sh` r2 termina con `exit 1` cuando falla un control. |
| Estado | Resuelto. |

## R-50 · La barrera podía abrirse fuera de plazo después de contar los descriptores, y el arranque aceptaba un `bin/client` con error o tardío

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 5 v3 (sin publicar); lo corrige el paso 5 v4 sobre `santi/carga-y-entrega` |
| Responsable | B (Tony); lo detectó la auditoría externa del paso 5 v3 |
| Base y entorno | `366ba28` + paso 5 v3. No depende del entorno. |
| Caso reproducible | (1) `control-barrera.py … plazo-fds`: `METRICS` responde a los 2 s y contar los descriptores tarda 2 s más, con plazo de 3 s. (2) `control-arranque.py … codigo2`: `bin/client` devuelve métricas válidas con código 2. (3) `control-arranque.py … tardio`: una respuesta válida llega a los 4 s con `start_timeout=3`. |
| Resultado esperado | Que la barrera no se abra después del plazo, cuente lo que cuente antes; que el arranque exija código 0 y una respuesta dentro del plazo. |
| Resultado obtenido | (1) La v3 miraba el reloj antes de `proxy.fds()`: la barrera se abrió a los 4 s. (2) y (3) `Proxy` aceptó los dos arranques. |
| Decisión | (1) El plazo se mira justo antes de `barrier.set()`, después de toda consulta. (2) `metrics()` exige que `bin/client` termine con 0 (`admin(..., check=True)`); el resto de los usos de `admin()` no cambia. (3) Después de validar `METRICS`, el arranque vuelve a mirar el reloj; fuera de plazo, falla sin reintentar. |
| Prueba que lo verifica | Con la v3, los tres controles dan "sí" (abierta fuera de plazo; arranque aceptado); con la v4, "no". |
| Estado | Resuelto. |

## R-51 · El control de administración caída podía terminar procesos ajenos

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | Control del paso 5 v3 (`paso5-v3-comparacion.sh` r2, fuera del repo); lo corrige la r3 |
| Responsable | B (Tony); lo detectó la auditoría externa del paso 5 v3 |
| Base y entorno | Cualquier máquina con otro `socks5d` corriendo con `-P 0`. |
| Caso reproducible | Correr la comparación r2 con otro proxy lanzado con los mismos argumentos. |
| Resultado esperado | Que un control mire y termine solo los procesos que creó. |
| Resultado obtenido | La r2 usaba `pgrep`/`pkill -f "socks5d .*-P 0"`: contaba y terminaba cualquier proxy con esos argumentos. |
| Decisión | `admin-caida.sh` anota su PID (el del proxy, por el `exec`) en `ADMIN_CAIDA_PID`; la r3 comprueba y termina solo ese PID. Ningún script de verificación usa `pkill`. |
| Prueba que lo verifica | `paso5-v4-comparacion.sh` r3: `grep -c 'pkill\|pgrep'` da 0; el control informa "PID … vivo después: 0". |
| Estado | Resuelto (scripts de verificación). |

## R-52 · Los escenarios 5 y 6 podían dar OK sin haber ejercido la carga que declaraban

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 6a v5 (sin publicar); lo corrige el 6a v6 sobre `santi/carga-y-entrega` |
| Responsable | B (Tony); lo detectó la auditoría externa del 6a v5 |
| Base y entorno | `56c7b3c` + 6a v5. No depende del entorno. |
| Caso reproducible | Escenario 5: un muestreador de `VmRSS` sin muestras (máximo 0, que pasa la cota), o una fuente que no manda nada. Escenario 6: un DNS que responde `lento.test` con NXDOMAIN al instante (0 resoluciones, 64 errores), o un solo eco por fase. |
| Resultado esperado | Que un escenario solo dé OK si la carga que declara existió: memoria muestreada, presión de escritura sobre túneles abiertos, consultas lentas en vuelo, la tasa de ecos prevista (`pruebas-de-carga.md` §2, regla 5). |
| Resultado obtenido | La v5 exigía solo "algún eco" y que su latencia cumpliera el umbral; con cero muestras de RSS daba OK, y atribuía los cero bytes a "buffers llenos" aunque la fuente no hubiera mandado nada. |
| Decisión | Cada fase de ecos exige 0 errores y al menos el 90 % de los previstos (clientes × duración / período). Escenario 5: los clientes que no leen son sockets que nunca leen después del pedido, y cada uno tiene que tener bytes en su cola de recepción (`FIONREAD`) antes y al final de la fase; el proxy tiene que informar al menos esos túneles en cada muestra (cada 1 s) durante la fase; al menos la mitad de las muestras de `VmRSS` previstas. El mensaje de los cero bytes solo habla de buffers llenos si la carga existió. Escenario 6: el DNS escribe cada 100 ms cuántas consultas lentas tiene en vuelo; en cada muestra de la fase B (cada 0,5 s) tiene que haber al menos una, y al menos la mitad de los pedidos por nombre esperando; los pedidos por nombre, sin errores y al menos uno completado. |
| Prueba que lo verifica | `paso6a-v6-comparacion.sh`: con un muestreador sin muestras, una fuente muda, un proxy que cierra el túnel cuando el cliente no lee, un DNS sin demora que responde NXDOMAIN y un solo eco por fase, la v5 da OK y la v6 FALLA en el escenario correspondiente. |
| Estado | Resuelto. |

## R-53 · El origen HTTP devolvía 404 con el `download_path` por defecto de los planes

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 6a v5 (sin publicar); lo corrige el 6a v6 |
| Responsable | B (Tony); lo detectó la auditoría externa del 6a v5 |
| Base y entorno | `56c7b3c` + 6a v5. |
| Caso reproducible | `GET /100M.bin` a `origen.py`: es el `download_path` por defecto de `throughput.jmx` y `justicia.jmx`. |
| Resultado esperado | 100 MiB. |
| Resultado obtenido | 404: `origen.py` solo aceptaba rutas numéricas (`/104857600.bin`). |
| Decisión | `origen.py` acepta los sufijos `K`, `M` y `G` (KiB, MiB, GiB): `/100M.bin` son 100 MiB y las rutas numéricas siguen igual. Los planes no cambian; el README lo explica. |
| Prueba que lo verifica | `paso6a-v6-comparacion.sh`: `/100M.bin` da 404 con la v5 y `200`, `Content-Length: 104857600` con la v6. |
| Estado | Resuelto. |

## R-54 · El veredicto de los escenarios ignoraba con qué código terminaba `socks5d`

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 6a v5 (sin publicar); lo corrige el 6a v6 |
| Responsable | B (Tony); lo detectó la auditoría externa del 6a v5 |
| Base y entorno | `56c7b3c` + 6a v5. |
| Caso reproducible | Un `socks5d` que termina con un código distinto de 0 al recibir SIGTERM (el auditor lo vio con `-11`). |
| Resultado esperado | `RESULTADO: FALLA` y código 1. |
| Resultado obtenido | La v5 guardaba `socks5d_salida` en el JSON, pero imprimía `RESULTADO: OK` y salía con 0. |
| Decisión | El veredicto final exige que `socks5d` termine con 0, y lo imprime en una línea propia. |
| Prueba que lo verifica | `paso6a-v6-comparacion.sh`: con un `socks5d` que sale con 1, la v5 da `RESULTADO: OK` (código 0) y la v6 `RESULTADO: FALLA` (código 1). |
| Estado | Resuelto. |

## R-55 · Los escenarios todavía podían dar OK con los túneles lentos cerrados o con pedidos por nombre sin terminar

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 6a v6 (sin publicar); lo corrige el 6a v7 sobre `santi/carga-y-entrega` |
| Responsable | B (Tony); lo detectó la auditoría externa del 6a v6 |
| Base y entorno | `56c7b3c` + 6a v6. No depende del entorno. |
| Caso reproducible | Escenario 5: un proxy que manda datos a cada cliente que no lee y después le cierra la escritura (FIN) solo a esos túneles: los datos siguen en la cola del cliente y `tunnels_current` no identifica qué túneles quedan abiertos. Escenario 6: pedidos por nombre que no terminan antes del plazo de drenaje (uno completado y 63 pendientes). |
| Resultado esperado | Que el escenario 5 falle si un túnel lento se cierra durante la medición, y el 6 si queda algún pedido pendiente al drenar. |
| Resultado obtenido | La v6 daba OK en los dos casos: `FIONREAD` mide bytes pendientes, que siguen después del FIN, y el contador global no distingue túneles; `asyncio.wait()` devolvía los pedidos pendientes y el código descartaba ese conjunto. |
| Decisión | Escenario 5: se mira el estado de cada socket lento con `poll` (`POLLRDHUP`, `POLLHUP`, `POLLERR`), sin leer, antes de la fase, cada 1 s durante la fase y al final; cualquiera con un cierre o un error del otro lado hace fallar la carga. Escenario 6: al vencer el drenaje (3 × demora + 30 s) se registran los pendientes, se cancelan y se espera su limpieza; si hubo alguno, el escenario falla. |
| Prueba que lo verifica | `paso6a-v7-comparacion.sh`: control 7 (proxy que cierra con FIN los túneles lentos después de mandarles datos) y control 8 (pedidos por nombre que quedan colgados después del primero): la v6 da OK y la v7 FALLA. |
| Estado | Resuelto. |

## R-56 · Un pedido cancelado durante el handshake dejaba su conexión abierta hasta el GC

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 6a v7 (sin publicar); lo corrige el 6a v8 sobre `santi/carga-y-entrega` |
| Responsable | B (Tony); observación menor de la auditoría externa del 6a v7 |
| Base y entorno | `56c7b3c` + 6a v7. No depende del entorno. |
| Caso reproducible | `control-cierre.py`: un servidor que acepta y nunca responde; `socks_open()` se cancela a los 0,2 s. |
| Resultado esperado | Que la conexión se cierre al cancelar (o al fallar el handshake), sin esperar al recolector. |
| Resultado obtenido | La v7 no cerraba el `StreamWriter` en ese camino: el servidor no vio el cierre en 1 s y asyncio avisó "unclosed transport" al recolectarlo. El veredicto del escenario 6 ya era correcto (R-55). |
| Decisión | `socks_open()` cierra el writer ante cualquier excepción del handshake, también la cancelación, antes de propagarla. |
| Prueba que lo verifica | `control-cierre.py`: con la v7, "transportes sin cerrar: 1; el servidor vio el cierre: no"; con la v8, "0; sí". |
| Estado | Resuelto. |

## R-57 · El lote de corridas finales podía mezclar resultados de otros lotes y aprobar sin datos

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 6b-3 v1 (sin publicar); lo corrige la v2, en `tony/paso6b/docs` |
| Responsable | B (Tony); lo detectó la auditoría externa del 6b-3 v1 |
| Base y entorno | `1d2234c` + 6b-3 v1. No depende del entorno. |
| Caso reproducible | (1) Volver a usar el mismo `--out`: la v1 conservaba las carpetas `corrida-*` del lote anterior y el resumen las leía todas (el auditor vio una corrida nueva de p95 12 ms y una vieja de 8 ms resumidas como "OK, 2 corridas, 10 ms"); si una corrida fallaba antes de escribir su JSON, el JSON anterior seguía contando. (2) Un `escenarios.json` con código 0 y `socks5d_salida: 0`, pero sin fases ni metadatos. |
| Resultado esperado | Que un lote resuma exactamente sus corridas, y que una corrida sin las cinco fases medidas, o de otro commit o con otra carga, no pueda aprobar. |
| Resultado obtenido | La v1 daba `RESULTADO: OK` en los dos casos. |
| Decisión | `corridas-finales.sh` exige que `--out` no exista o esté vacío y escribe `lote.json` (commit, fecha, cantidad de corridas y parámetros, que pasa explícitos a cada corrida). `resumen-corridas.py` resume `corrida-1` … `corrida-N` del lote (otra carpeta no cuenta; una que falta es fallida) y valida cada una: código 0, `socks5d` con 0, las cinco fases con n, previstos, errores, p50, p95 y p99, y commit y parámetros iguales a los del lote. Las medianas usan solo las corridas válidas. |
| Prueba que lo verifica | `paso6b3-controles.sh` r2: reutilizar el directorio da código 2; con la v1 del resumen, un JSON sin fases, una corrida de otro commit o con otra carga y una carpeta de otro lote dan `OK`; con la v2, `FALLA` y el motivo. |
| Estado | Resuelto. |

## R-58 · El resumen de las corridas perdía el p50, y la CPU y el calentamiento no medían lo que parecían

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 6b-3 v1 (sin publicar); lo corrige la v2 |
| Responsable | B (Tony); lo detectó la auditoría externa del 6b-3 v1 |
| Base y entorno | `1d2234c` + 6b-3 v1. |
| Caso reproducible | El `resumen.md` de la v1; el registro del §6 en `escenarios.json`; la corrida de calentamiento de `corridas-finales.sh`. |
| Resultado esperado | El p50 en el resumen (la regla 7 pide mediana); la CPU y la memoria de cada proceso que pide el §6 del diseño, con su alcance explícito; un calentamiento que caliente los procesos que se miden. |
| Resultado obtenido | La tabla y el agregado solo tenían p95 y p99. La CPU era solo la del proxy, de todo el escenario (incluida la línea base directa), sin decirlo. El calentamiento era una corrida aparte: cada corrida arranca su propio proxy, origen y DNS, así que no calentaba nada de lo medido. |
| Decisión | El resumen lleva p50, p95 y p99 por corrida y la mediana de los tres por fase. `escenarios.py` registra CPU y `VmRSS` del proxy, el generador (su propio proceso), el origen y el DNS, con `alcance: escenario completo, incluida la línea base directa`. `--calentamiento S` hace, antes de cada escenario, S segundos de ecos directos y S por el proxy que se descartan, y espera que el proxy vuelva a 0 conexiones; `corridas-finales.sh` lo usa en cada corrida (15 s por defecto) y ya no hace una corrida aparte. |
| Prueba que lo verifica | `paso6b3-controles.sh` r2: en el JSON de una corrida, `calentamiento` con sus ecos, `cpu_por_proceso` con los cuatro procesos y `alcance`; en `resumen.md`, la columna p50 y la mediana de p50. |
| Estado | Resuelto. |

## R-59 · El resumen todavía aprobaba corridas vacías, el calentamiento fallido no frenaba la medición y dos lanzadores podían tomar el mismo directorio

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | 6b-3 v2 (sin publicar); lo corrige la v3, en `tony/paso6b/docs` |
| Responsable | B (Tony); lo detectó la auditoría externa del 6b-3 v2 |
| Base y entorno | `1d2234c` + 6b-3 v2. No depende del entorno. |
| Caso reproducible | (1) Una corrida con `codigo` 0 y `escenarios.json` igual a `{}`; un `lote.json` con `corridas: 0`; un p95 `Infinity`. (2) Un calentamiento que termina con el proxy sin volver a 0 conexiones. (3) Dos lanzadores con el mismo `--out` vacío al mismo tiempo. |
| Resultado esperado | (1) Que esas corridas no sean válidas y que un lote pida un entero positivo de corridas. (2) Que el escenario no se mida sobre una base corrida y la corrida falle. (3) Que solo uno de los dos lanzadores use el directorio. |
| Resultado obtenido | (1) La v2 contaba `{}` como válida (sus comprobaciones dependían de que el JSON no estuviera vacío), daba `OK` con `corridas: 0` y llevaba `Infinity` a la mediana. (2) La v2 medía los dos escenarios y daba éxito; en el 5, el cierre se compara con las conexiones del principio. (3) Los dos podían ver el directorio vacío antes de que alguno escribiera `lote.json`. |
| Decisión | (1) El resumen corre todas las comprobaciones siempre; un JSON vacío o que no es un objeto no es una corrida; cada fase exige n, previstos y errores enteros (n > 0, errores 0) y p50, p95 y p99 numéricos y finitos; `lote.json` tiene que pedir un entero positivo (si no, código 2). (2) Si el calentamiento tiene errores o el proxy no vuelve a 0 conexiones en 30 s, el escenario no se mide, da FALLA y el diagnóstico queda en el JSON. (3) El lanzador reserva el directorio con `mkdir DIR/.reserva`, que es atómico, antes de escribir nada. |
| Prueba que lo verifica | `paso6b3-controles.sh` r3: corrida `{}`, lote con 0 corridas y p95 `Infinity`: la v2 da `OK` y la v3 no; con un proxy que no descuenta las conexiones cerradas, la v2 mide y da `OK` y la v3 no mide y da `FALLA`; seis lanzadores en paralelo sobre el mismo directorio: uno sigue y cinco salen con 2. |
| Estado | Resuelto. |

## R-60 · Los escenarios 5 y 6 podían medir al generador en lugar del proxy

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | Revisión de los scripts de carga, `santi/carga-y-entrega` |
| Responsable | A (Santi) |
| Base y entorno | `3411d54`. No depende del entorno. |
| Caso reproducible | (1) Una traba del proxy de 1 s en una fase de 50 clientes × 300 ecos. (2) Un generador (Python, un core) saturado. |
| Resultado esperado | Que una traba del proxy se vea en el p99 y que una fase con el generador saturado no cuente como medición del proxy (`pruebas-de-carga.md` §1: "un generador que espera"; regla 4). |
| Resultado obtenido | (1) Cada eco se medía desde su envío real: durante la traba cada cliente registraba una sola muestra lenta y los ecos que no llegó a mandar no contaban. Son 50 de 15 000 muestras (0,33 %): el p99 no la veía y el 90 % de ecos previstos (R-52) admite hasta 3 s de traba. (2) La CPU se registraba solo para el escenario completo y no era criterio. |
| Decisión | (1) Cada eco se mide desde cuándo tocaba enviarlo (omisión coordinada): los ecos atrasados suman la espera. (2) Cada fase medida registra la CPU del generador y del proxy, y con el generador sobre el 80 % de un core la fase no vale. Se documenta en `pruebas-de-carga.md` §2 junto con las demás salvaguardas. |
| Prueba que lo verifica | Corrida corta de `escenarios.sh todo` (4 s por fase): los dos escenarios dan `OK` y cada fase trae `cpu_generador_pct`, `cpu_proxy_pct` y `generador_ok`. |
| Estado | Resuelto. Las corridas finales se hacen con esta versión. |

## R-61 · Con los registros en el disco de Windows, el proxy se trababa ~1 s y el escenario 2 fallaba

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | Corrida de JMeter, `santi/carga-y-entrega` |
| Responsable | A (Santi) |
| Base y entorno | `3411d54` + cambios de `7187258`. WSL2; `jmeter.sh` con `--out` en `/mnt/e` (disco de Windows, DrvFs). |
| Caso reproducible | Escenario 2 a 100 túneles/s con el directorio de la corrida en `/mnt/e`: el proxy corre ahí y escribe `access.log` y `credentials.log`. |
| Resultado esperado | p99 parejo, como en la línea base: en la corrida directa (sin proxy) no hubo ninguna pausa. |
| Resultado obtenido | p99 896 ms (p95 149). En `access.log` hay 14 huecos de 0,3 a 1,4 s sin ningún túnel nuevo, y en cada uno los 50 hilos de JMeter quedan esperando a la vez; 0 desbordes de la cola de `accept`. El volcado de `log_buffer` (un `write` por vuelta del loop, en el hilo principal) tarda hasta ~1 s en DrvFs y frena todo el proxy. |
| Decisión | `jmeter.sh` corre cada medición en un directorio temporal del disco de WSL y la copia a `--out` al terminar. `escenarios.py` ya lo hacía (`tempfile.mkdtemp`). En el proxy no se cambia nada: con un disco local la escritura no se nota (escenario 2: p99 154 ms a 100/s, igual que a 50/s). Limitación declarada: un disco que se traba frena al proxy, porque los registros se escriben desde el hilo principal (`decisiones.md` §5, "Registro de acceso"). |
| Prueba que lo verifica | El mismo escenario con el directorio en el disco de WSL: 50 y 100/s dan OK con p99 151 y 154 ms. Lote `resultados/jmeter-2`. |
| Estado | Resuelto en el arnés. |

## R-62 · El resumen de JMeter culpaba al proxy de límites del entorno y no veía el núcleo del proxy lleno

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-06 |
| Paso y rama | Corrida de JMeter, `santi/carga-y-entrega` |
| Responsable | A (Santi) |
| Base y entorno | `7187258`. No depende del entorno. |
| Caso reproducible | (1) Escenario 3 con 500 descargas: un `Connection reset` del origen en la corrida directa. (2) Escenario 2 a 400/s: ni la corrida directa ni la del proxy llegan a la tasa (325 y 323/s). (3) Escenario 3 con 10 descargas o más: el proceso del proxy marca 65 a 80 % de CPU. |
| Resultado esperado | (1) y (2): que una falla de la línea base no cuente como falla del proxy (regla 2: si los dos se frenan igual, el límite no es del proxy). (3) Saber si el núcleo del proxy está lleno (regla 4). |
| Resultado obtenido | (1) y (2) daban FALLA. (3) `observe.sh` mide `utime + stime` del proceso, que no incluye el softirq: el trabajo del kernel para entregar los paquetes por veth y netem corre en el núcleo del que envía y no se le cuenta a nadie. |
| Decisión | (1) y (2) Un tercer veredicto, NO CONCLUYE: la línea base tiene errores, no llega a la tasa o JMeter falla. En el 2, si la línea base no llega a la tasa, el proxy tiene que lograr el 95 % de lo que logró ella. (3) `jmeter.sh` registra `nucleos.csv` (uso de cada núcleo desde `/proc/stat`, con irq y softirq) y el escenario 3 informa el núcleo del proxy. |
| Prueba que lo verifica | Lote `resultados/jmeter-1` resumido otra vez: el 3 con 500 descargas da NO CONCLUYE. Lote `jmeter-2`: el 2 a 400/s da NO CONCLUYE y el núcleo del proxy llega al 94-100 %, del que ~65 % es softirq, desde 10 descargas. |
| Estado | Resuelto. |

## R-63 · El cierre ante señales cortaba las descargas largas y dejaba colgados a los clientes nuevos

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-07 |
| Paso y rama | Paso 7a (devolución de la preentrega), `tony/paso7a/cierre` |
| Responsable | B (Tony), sobre `main.c` y `jmeter.sh` (A) y `mng.c` (C); lo audita el grupo |
| Base y entorno | `49f14c9`. No depende del entorno. |
| Caso reproducible | (1) Con una conexión abierta, SIGTERM y después una conexión nueva a cualquiera de los dos puertos. (2) Una descarga de 20 MiB por el proxy a 2 MiB/s y SIGTERM con la descarga en curso (la cátedra: `curl --limit-rate 2M` de una ISO, `curl: (18) end of response with … bytes missing`). (3) Una sesión de administración autenticada como única conexión, SIGTERM y después `METRICS`. (4) En `jmeter.sh`, un `METRICS` que no responde o un proxy que no termina con la señal; y `resumen-jmeter.py` con un `metrics-drenado.txt` vacío. |
| Resultado esperado | (1) Rechazo inmediato (`ECONNREFUSED`). (2) La descarga termina entera: la consigna pide esperar a que terminen las conexiones; para forzar el apagado está la segunda señal. (3) La sesión sigue atendida hasta su `QUIT`. (4) La parada termina dentro de un plazo, queda registrado qué pasó y un drenaje sin confirmar no aprueba. |
| Resultado obtenido | (1) Los sockets pasivos se sacaban del selector pero no se cerraban: la conexión nueva quedaba en el backlog hasta que el servidor terminaba. (2) El plazo global de 5 s (`CONFIG_SHUTDOWN_GRACE_MS`) cortaba la descarga: curl 18 con unos 2 MB sin recibir. (3) `serve` miraba solo `conn_count()`: sin conexiones SOCKS terminaba enseguida y la sesión se cortaba sin responder. (4) `parar_proxy` hacía `wait` sin plazo y `METRICS` no tenía plazo: con el cierre nuevo, el lote podía quedar colgado; el PID salía de `pgrep -n -x socks5d`, el más reciente de toda la máquina; y el resumidor tomaba un `conns_current` ausente como 0, así que aprobaba. (5) En la auditoría del 7a v1: con `metrics-antes.txt` y `metrics-despues.txt` vacíos, el escalón del escenario 3 daba OK; el drenaje aceptaba un `conns_current 0` llegado después de su plazo total; y si el proxy seguía vivo después de SIGKILL, la parada esperaba sin plazo. |
| Decisión | Decisión 12 nueva. Con la primera señal, `conn_stop_accepting` y `mng_stop_accepting` desregistran los sockets pasivos y `main`, su dueño, los cierra y los deja en -1. Sin plazo global: `serve` sale cuando `conn_count() + mng_count()` llega a 0 (`mng_count()` es nuevo) o con la segunda señal. En `jmeter.sh`: plazo por consulta (`CONSULTA_S`), plazo total del drenaje (`DRENAJE_S`) con `drenado-fallido.txt` si no se confirma `conns_current 0`, parada con plazo (`PARADA_S`), segunda señal y SIGKILL, todo registrado en `parada.txt`, y el PID es el del lanzador de la corrida. Cada consulta del drenaje tiene como plazo lo que queda del total, medido en centésimas con un reloj monotónico (`/proc/uptime`), y una respuesta que llega después del límite no se acepta (en la v2 del 7a se redondeaba a segundos enteros y, por la fracción perdida, podía aceptar un 0 llegado hasta casi 1 s tarde). Si el proxy sigue vivo 5 s después de SIGKILL, se anota, se guarda la evidencia y el lote se detiene sin esperarlo. Las capturas de antes y después anotan su falla en `consultas-fallidas.txt`. En `resumen-jmeter.py`: quedaron conexiones, salida distinta de 0 o más de una señal, FALLA; drenaje, salida o métricas de antes y después sin confirmar, NO CONCLUYE; los contrastes usan solo contadores presentes en las dos capturas. |
| Prueba que lo verifica | `signals_test.sh` reescrito: rechazo `ECONNREFUSED` en los dos puertos con una conexión de control ya aceptada; descarga de 20 MiB íntegra (curl 0, tamaño y SHA-256) que termina más de 5 s después de la señal; sesión de administración que responde `METRICS` completo y sale con 0 tras `QUIT`; segunda señal que corta una descarga que seguía avanzando. Con el binario de `49f14c9` fallan los tres primeros. Controles del arnés de JMeter con dobles del proxy y de `METRICS` (`paso7a-jmeter-controles.sh`, fuera del repo): una `METRICS` que no responde, una que responde tarde, un proxy que necesita la segunda señal, uno que solo termina con SIGKILL, uno que ni así, capturas fallidas y evidencia incompleta. |
| Estado | Resuelto en `tony/paso7a/cierre`, pendiente de la auditoría del grupo. |

## R-64 · El cliente de administración era un pasamanos de stdin: el usuario escribía el protocolo

| Campo | Contenido |
|-------|-----------|
| Fecha | 2026-12-07 |
| Paso y rama | Paso 7b (devolución de la preentrega), `tony/paso7a/cierre` |
| Responsable | B (Tony), sobre el cliente de C (Mats); lo audita el grupo |
| Base y entorno | `202def8`. No depende del entorno. |
| Caso reproducible | (1) `printf "ADDUSER nuevo nuevo\n" \| ./bin/client` (el ejemplo de la cátedra): `+OK usuario agregado`, `+OK chau`. (2) `./bin/client add-user pablito pass1234`, como pide la recomendación general de la cátedra. (3) `connect`, `send` y `read` sobre un socket bloqueante, sin plazo. |
| Resultado esperado | Una interfaz de línea de comandos: el usuario no escribe el protocolo ni lee sus respuestas crudas (§2.5); E/S no bloqueante (§2.2, §3). |
| Resultado obtenido | (1) Cada línea de stdin viajaba tal cual y la respuesta se mostraba cruda. (2) Código 2: "argumento no aceptado". (3) Un servidor que aceptaba y no respondía dejaba al cliente esperando para siempre. (4) En la auditoría del 7b v1: `+OKAY` pasaba por `+OK` (en `AUTH` y como respuesta: código 0), `-ERR` sin código daba 1, una línea con LF solo o con un NUL se aceptaba, `conns_total n/a` daba 0, y con el plazo vencido se aceptaban respuestas que ya estaban en el buffer, porque el plazo se miraba solo al entrar en `poll`. |
| Decisión | Decisión 8 nueva: un subcomando por invocación (`add-user`, `del-user`, `passwd`, `users`, `metrics`, `config`, `set`), operandos validados antes de conectar, socket no bloqueante con `poll` y un único plazo de 10 s con `CLOCK_MONOTONIC`, `-L` solo numérica (como el servidor: sin DNS), salida para personas y `clave valor` para `metrics` y `config`, y códigos 0 (completo), 1 (rechazado), 2 (uso) y 3 (sin sesión o sin resultado confirmado). Las respuestas se validan antes de interpretarlas (CRLF, `0x20`–`0x7E`, `+OK` y `-ERR CÓDIGO` como tokens completos, el punto final, los valores decimales de las métricas conocidas): una mal formada da 3. El plazo se mira en cada vuelta de la E/S, aunque avance sin esperar. Los arneses que usaban el cliente por stdin (`socks_check.py`, `escenarios.py`, `jmeter.sh`) pasan a los subcomandos; las pruebas del protocolo, a `mng_proto_test.sh`, directo al puerto. |
| Prueba que lo verifica | `mng_test.sh` reescrito: cada subcomando y su salida, los códigos 0 a 3, la inyección de un `DELUSER` en un operando (código 2, sin conectar), servidores falsos (mudo, `AUTH` confirmado a los 6 s y después mudo, lista sin punto final, corte antes de confirmar, `-ERR TIMEOUT`, `QUIT` perdido, respuestas de a un byte) y envíos parciales con `EAGAIN` forzados con una biblioteca precargada; respuestas mal formadas (`+OKAY` en `AUTH` y en el comando, `-ERR` sin código, LF solo, un NUL, una métrica no decimal: código 3, stdout vacío y "sin confirmar"); un reloj adelantado con otra biblioteca precargada, con las respuestas ya en el buffer (código 3); y un `QUIT` sin respuesta hasta el final del plazo (conserva el 0). `mng_proto_test.sh`: saludo, autorización, listas, dot-stuffing, errores, pipelining y cierre. |
| Estado | Resuelto en `tony/paso7a/cierre`, pendiente de la auditoría del grupo. |
