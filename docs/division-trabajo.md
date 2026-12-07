# División del trabajo

Reparto entre los tres integrantes. Los puntos son una estimación de esfuerzo relativo. Las
decisiones a implementar están en [decisiones.md](decisiones.md).

| Rol | Integrante | Área |
|-----|-----------|------|
| **A** | Santi | Núcleo de entrada/salida |
| **B** | Tony | Protocolo SOCKS |
| **C** | Mats | Administración, métricas y registro |

## 1. Primera entrega

| A (Santi): núcleo de E/S | Pts | B (Tony): SOCKS | Pts | C (Mats): administración | Pts |
|---|---|---|---|---|---|
| `main`, `args`, sockets pasivos | 2 | Saludo | 1 | Especificación del protocolo | 2 |
| Selector con `epoll` y sus tests | 3 | Autenticación (RFC 1929) | 2 | Servidor de administración | 4 |
| Límites y exceso de clientes | 2 | Request | 2 | Cliente interactivo | 3 |
| Copia, backpressure y cierre parcial | 4 | Pool DNS y retención del fd | 4 | Usuarios y configuración | 2 |
| Timeouts y señales | 2 | Connect con reintentos | 3 | Métricas | 1 |
| Namespaces y observación | 1 | Códigos de error | 1 | Registro de acceso | 1 |
| Generador propio (si JMeter no alcanza) | 1 | Tests de parsers e integración | 1 | Planes de JMeter | 2 |
| | | Origen y scripts de carga 5 y 6 | 1 | | |
| **Total** | **15** | **Total** | **15** | **Total** | **15** |

Las pruebas de carga se detallan en [pruebas-de-carga.md](pruebas-de-carga.md). Los tres analizan
los resultados.

## 2. Segunda entrega: POP3

| A | B | C |
|---|---|---|
| Enganche en la copia, activación por puerto 110 y pruebas (2) | Parser de `USER`/`PASS` y respuestas (2) | Registro, `-N` y activación en caliente (2) |

## 3. Informe

| Sección | Responsable |
|---------|-------------|
| 1. Índice | C |
| 2. Protocolos y aplicaciones | B (SOCKS) y C (administración) |
| 3. Problemas encontrados | B, con aportes de todos |
| 4 a 6. Limitaciones, extensiones y conclusiones | Los tres |
| 7. Ejemplos de prueba | B (funcionales) y A (carga) |
| 8. Guía de instalación | A |
| 9. Instrucciones de configuración | C |
| 10. Ejemplos de configuración y monitoreo | C |
| 11. Documento de diseño | A |
| README | C |

## 4. Archivos de cada uno

```text
src/
├── lib/       buffer, parser, parser_utils, selector, stm, netutils (cátedra)   A
├── shared/    mng_proto.h                                                       C
├── server/
│   ├── main, args, config, fd_limits, listener, conn, copy, nio, addr, clock, direction   A
│   ├── socks5, parse, hello, auth, request, reply, handshake, resolver,
│   │   connect, policy                                                          B
│   ├── mng, mng_cmd, users, metrics, access_log, credentials_log, log_buffer    C
│   └── dissector                                          B (segunda entrega)
└── client/      main, client_args, mng_conn                                     C
test/
├── unit/          tests con check: cada uno los de sus módulos
├── integration/   B (mng_test.sh: C)
└── stress/        los tres (ver pruebas-de-carga.md)
```

El Makefile descubre los `.c` solo: agregar un archivo no lo modifica. Los plazos viven en `conn` (no
hay un módulo `timeouts`).

`config.c` es de A (valores, límites y validación). La "configuración" de C son los comandos de
administración que la consultan y cambian con `config_foreach` y `config_set`.

## 5. Interfaces

Los headers se escribieron primero, con *stubs* que compilaban. Qué garantiza cada uno, quién llama a
quién y por qué: [contratos.md](contratos.md). `make stubs` lista lo que falta implementar: hoy solo el
disector POP3 de la segunda entrega, que no aplica.

Cambiar un header requiere el acuerdo de los tres.

## 6. Hitos

1. CONNECT a IPv4 sin autenticación; la administración responde a un comando.
2. Autenticación, IPv6, FQDN y reintentos; métricas y usuarios en caliente.
3. Cierre parcial, timeouts y registro; 500 clientes bajo ASan o Valgrind.
4. Pruebas de carga, informe y prueba desde un clon limpio.

## 7. Forma de trabajo

El enunciado (§3) dice que no aprueba quien no pueda defender su participación.

- Cada PR lo revisa otro integrante: A (Santi) → B (Tony) → C (Mats) → A (Santi).
- Los commits los hace quien escribió el código. No se reescribe la historia: se entrega.
- Antes de entregar, cada uno explica a los demás el módulo de otro.
- Se trabaja en Linux o WSL: el código no compila nativo en Windows.
