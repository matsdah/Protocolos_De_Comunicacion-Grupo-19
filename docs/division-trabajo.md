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
├── lib/       buffer, parser, selector, stm, netutils (cátedra)
├── shared/    constantes del protocolo de administración      C
├── server/
│   ├── main, args, config, listener, conn, copy, timeouts     A
│   ├── hello, auth, request, resolver, connect, reply         B
│   ├── mng, mng_parser, users, metrics, access_log            C
│   └── dissector_pop3                                         segunda entrega
└── client/                                                    C
test/          unit/, integration/, stress/
```

Hoy todo está en `src/`. Se mueve en un solo commit, con `git mv` y ajustando el Makefile, antes de
empezar a programar.

## 5. Interfaces a escribir primero

Se acuerdan entre los tres. Con ellas cada uno avanza sin esperar a los demás.

| Header | Dueño | Lo usan |
|--------|-------|---------|
| `conn.h`: estados y `struct` de conexión | A | B |
| `config.h`: timeouts, buffers, autenticación, disectores | A | B, C |
| `resolver.h`: pedir y recibir resultados | B | A |
| `users.h`: verificar, alta, baja, listar | C | B |
| `metrics.h`: contadores | C | A, B |
| `access_log.h`: inicio, fallo y fin | C | A, B |

Estados de una conexión:

```text
HELLO_READ → HELLO_WRITE → AUTH_READ → AUTH_WRITE → REQUEST_READ
   (0x00 salta AUTH)          │ falla → responde y cierra
REQUEST_READ → RESOLVING (solo FQDN) → CONNECTING ⟲ siguiente IP
             → REPLY_WRITE → COPY → DONE
Cualquier fallo del request → REPLY_WRITE con error → cierre
```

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
