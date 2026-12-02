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
