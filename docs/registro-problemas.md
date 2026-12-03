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
