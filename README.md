# Protos TP — Proxy SOCKSv5

Trabajo Práctico Especial de **Protocolos de Comunicación** (ITBA), 2º cuatrimestre 2026.

Servidor proxy SOCKSv5 ([RFC 1928](https://www.rfc-editor.org/rfc/rfc1928)) con autenticación
usuario/contraseña ([RFC 1929](https://www.rfc-editor.org/rfc/rfc1929)), escrito en C11 con
sockets no bloqueantes multiplexados, más un protocolo y cliente propios de monitoreo/configuración.

> Este README es preliminar: se va completando a medida que avanza el TP.
> El estado de avance está en [TODO.md](TODO.md).

## Estructura del repositorio

| Ruta | Contenido |
|------|-----------|
| `docs/enunciado-2026-2-r0.txt` | Enunciado del TP (revisión 0). |
| `docs/notas-diseno-protocolo.txt` | Notas de clase sobre diseño del protocolo de monitoreo. |
| `docs/decisiones.md` | Decisiones de diseño y puntos pendientes. |
| `docs/pruebas-de-carga.md` | Diseño de las pruebas de carga. |
| `docs/division-trabajo.md` | Reparto de responsabilidades. |
| `docs/contratos.md` | Contratos entre módulos: leer antes de programar. |
| `src/lib/` | Librerías base de la cátedra. |
| `src/shared/` | Lo que comparten servidor y cliente. |
| `src/server/` | Servidor proxy y de administración. |
| `src/client/` | Cliente de administración. |
| `test/unit/` | Tests unitarios. |
| `catedra/ejemplo/` | Ejemplo de la cátedra (`main.c`, `socks5nio.c`) usado como referencia; no se compila. |
| `Makefile` | Construcción del proyecto. |
| `TODO.md` | Lista de tareas pendientes. |

## Compilación

Requiere un entorno Linux (o WSL) con `gcc` y `make`. Para los tests unitarios hace falta
la librería [check](https://libcheck.github.io/check/):

```sh
sudo apt install build-essential pkg-config check
make                # compila bin/socks5d y bin/client
make test           # compila y corre los tests unitarios
make SAN=1          # compila con ASan y UBSan (antes, make clean)
make CFLAGS=-O2     # compila optimizado (antes, make clean)
make check-headers  # verifica que cada header compile solo
make stubs          # lista lo que falta implementar
make clean          # borra los artefactos
```

## Código de terceros

Los siguientes archivos fueron provistos por la cátedra (Juan F. Codagnone) durante la cursada y
se incorporan con su autoría original en el historial de git (`git log --follow -- src/lib/<archivo>`):

- En `src/lib/`: `buffer`, `netutils`, `parser`, `parser_utils`, `selector`, `stm` y `tests.h`; en
  `test/unit/`, sus `*_test.c`. El grupo modificó `buffer.h`, `selector` y `stm`
  (ver `docs/contratos.md`, §10).
- `src/server/args.{c,h}` (parseo de argumentos de línea de comandos).
- `catedra/ejemplo/main.c`, `catedra/ejemplo/socks5nio.c`.
