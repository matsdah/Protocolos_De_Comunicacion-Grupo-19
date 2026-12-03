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
| Estado | Pendiente del grupo |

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
| Estado | Pendiente del grupo |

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
| Estado | Pendiente del grupo. `EAI_NODATA` se verifica con DNS real en el paso del resolver. |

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
| Estado | Pendiente del grupo (opción D). |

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
