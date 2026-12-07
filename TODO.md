# TODO — TP Especial 2026/2 (Proxy SOCKSv5)

Checklist de lo que falta para cumplir el [enunciado](docs/enunciado-2026-2-r0.txt).
Las referencias `§x.y` apuntan a las secciones del enunciado. Marcar con `[x]` al completar.

> **Requisitos de aprobación (§3):** material completo, solo librerías aprobadas, E/S **no bloqueante**
> correcta (lecturas, escrituras y `connect` por suscripción al selector) y manejo correcto de
> **lecturas/escrituras parciales**. No negociables.

---

## 0. Setup del equipo
- [ ] Todos con entorno Linux/WSL: `sudo apt install build-essential pkg-config check valgrind curl netcat-openbsd`
- [x] Correr `make` y `make test` (los tests de la cátedra usan `check`) y verificar que pasan (en `main`: 23 suites, 0 fallas)
- [ ] Pedir a la cátedra el parche `0002` (la numeración salta de 0001 a 0003; ver si falta algo)
- [ ] Hacer el resto de las consultas a la cátedra de `docs/decisiones.md` §6: fecha límite, plataforma de corrección, si `check` requiere aprobación (§2.8) y cómo declarar el uso de IA
- [x] Acordar estructura de carpetas (`src/<capa>/include/` y `src/<capa>/src/` para `lib`, `shared`, `server` y `client`) y actualizar el `Makefile`
- [x] Acordar convenciones: branches por feature, PRs/reviews, estilo de código, mensajes de commit (`CLAUDE.md` y `docs/division-trabajo.md` §7)
- [x] Completar `version()` en `src/server/src/args.c` (grupo 19, licencia MIT en `LICENSE`)
- [x] Integrar en `main` el trabajo SOCKS de Tony (los PRs #6–#12 se habían mergeado en cadena sobre sus ramas; entró con el merge de `tony/paso5/integracion`)

## 1. Núcleo SOCKSv5 — RFC 1928 (§1.1, §1.3, §1.4, §1.5, §2.2)
- [x] Parser `hello` (VER + NMETHODS + METHODS) usando `parser`/`buffer`, con tests
- [x] Respuesta de método elegido (0x00 / 0x02 / 0xFF si no hay método aceptable)
- [x] Parser `request` (VER, CMD, RSV, ATYP, DST.ADDR, DST.PORT) con ATYP IPv4, IPv6 y FQDN, con tests
- [x] Soportar `CMD = CONNECT`; responder `0x07 Command not supported` para BIND/UDP ASSOCIATE (`socks_test.sh`)
- [x] Adaptar `catedra/ejemplo/socks5nio.c` a `src/` (máquina de estados con `stm` + `selector`: tabla de estados en `conn.c`; la lógica de cada estado va en `handshake.c`)
- [x] `main.c` del servidor usando `args` (`-l -p -L -P -u -N -h -v`) y linkear `bin/socks5d` en el `Makefile`
- [x] Socket pasivo escuchando en IPv4 e IPv6 (dual-stack o dos sockets)
- [x] Resolución DNS sin bloquear el selector (`getaddrinfo` en un thread + `selector_notify_block`)
- [x] `connect` no bloqueante (`EINPROGRESS` → OP_WRITE → `getsockopt(SO_ERROR)`)
- [x] Si un FQDN resuelve a varias IPs, probar la siguiente cuando una falla (§1.4)
- [x] Reply con todos los códigos posibles mapeando `errno`/`getaddrinfo` (0x01–0x08) y BND.ADDR/BND.PORT (§1.5)
- [x] Estado COPY: reenvío bidireccional con buffers, respetando escrituras parciales y backpressure
- [x] Cierre ordenado: half-close (`shutdown`) cuando un extremo termina de enviar
- [ ] Probar con `curl --socks5 ...` y `curl --socks5-hostname ...` (IPv4, IPv6, FQDN). `socks_test.sh` ya cubre `--socks5-hostname` con FQDN y túneles a IPv4/IPv6 literales; falta `curl --socks5` a mano
- [x] Cerrar el plazo y la cola del DNS: confirmados 10 s y 1024 pedidos (decisión 5)

## 2. Autenticación usuario/contraseña — RFC 1929 (§1.2)
- [x] Parser de sub-negociación (VER=0x01, ULEN, UNAME, PLEN, PASSWD), con tests
- [x] Estados AUTH_READ / AUTH_WRITE en la máquina de estados
- [x] Base de usuarios en memoria cargada desde `-u user:pass`
- [x] Alta/baja/modificación de usuarios en runtime (ver §5)

## 3. Concurrencia, performance y robustez (§1.1, §2.3)
- [x] Soportar ≥ 500 clientes simultáneos (`epoll`; prueba: `test_scale` en `conn_test.c`, 600 túneles)
- [x] Timeouts para conexiones inactivas / handshakes colgados (plazos por estado en `conn.c`)
- [ ] Pool de estructuras de conexión (ya presente en el ejemplo; opcional: hoy `conn.c` reserva cada conexión con `calloc`)
- [x] Manejo de señales (SIGTERM/SIGINT → cierre limpio; ignorar SIGPIPE). Prueba: `test/integration/signals_test.sh`
  - [x] Devolución de la cátedra (R-63): la primera señal cierra los dos sockets pasivos (rechazo en el acto) y espera, sin plazo global, a que terminen las conexiones SOCKS y las sesiones de administración; la segunda corta. `jmeter.sh` acota la parada y `resumen-jmeter.py` no aprueba un drenaje sin confirmar
- [x] `-O2 -g` por defecto en el `Makefile` (devolución de la cátedra; es con lo que se midió)
- [x] No cargar mensajes grandes en memoria; buffers de tamaño acotado (configurable)
- [x] Pasar `valgrind` sin leaks ni accesos inválidos (`socks5d` con 500 clientes: `socks_test.sh` con `SOCKS_TEST_WRAPPER`)

## 4. Métricas (§1.6)
- [x] Conexiones históricas
- [x] Conexiones concurrentes
- [x] Bytes transferidos (por sentido y totales)
- [x] Extras: auth fallidas, respuestas por código (incluye fallos de conexión y DNS), pico de concurrencia, líneas de registro perdidas, uptime

## 5. Protocolo de monitoreo y configuración (§1.7, §2.5)
Ver notas de clase en [docs/notas-diseno-protocolo.txt](docs/notas-diseno-protocolo.txt).

- [x] Transporte: TCP (orientado a conexión y confiable)
- [x] Elegir formato texto o binario y documentar la decisión:
  - Texto: alfabeto, encoding, fines de línea, cómo se marca el fin de mensaje
  - Binario: estructura de los mensajes, campos de longitud variable, endianness (network byte order), campos RSV
  - Si es binario, serializar campo por campo en un buffer (no mandar structs crudos con `send`: padding/alineación y endianness dependen del compilador/arquitectura)
- [x] Definir quién inicia la comunicación (¿el servidor manda un saludo o el cliente arranca?)
- [x] Future-proof: campo de versión, headers, bytes reservados
- [x] Autenticación del administrador (user/pass o token)
- [x] Decidir sobre encriptación (y si no se implementa, justificarlo en Limitaciones del informe)
- [x] Códigos de estado en todas las respuestas
- [x] Especificar la máquina de estados del protocolo (AUTORIZACIÓN → TRANSACCIÓN; dos estados no justifican `stm`)
- [x] Definir cómo y quién cierra la conexión
- [x] Documentarlo en detalle (estilo RFC) en `docs/`
- [x] Servidor de management escuchando en `-L` / `-P`, también no bloqueante dentro del mismo selector
- [x] Comandos: consultar métricas
- [x] Comandos: alta / baja / listado de usuarios
- [x] Comandos: cambiar configuración en runtime (`CONFIG`/`SET` sobre la tabla de `config.c`)
- [x] `mng.c` incluye `config.h` pero no llama a ninguna función de `config`: lo usa por `CONFIG_MNG_SESSIONS_MAX`, una macro que `nm -u` no ve; quedan el include y la flecha (aclarado en `docs/contratos.md` §2)

## 6. Cliente de monitoreo/configuración (§2.5, §2.7)
- [x] Aplicación cliente en C11 que implemente el protocolo de §5
- [x] Argumentos de línea de comandos uniformes con el servidor y según POSIX Utility Conventions (§2.4)
- [x] Linkear `bin/client` en el `Makefile`
- [x] Devolución de la cátedra (R-64): subcomandos (`client add-user pablito pass1234`), sin modo stdin, socket no bloqueante con un plazo de 10 s y códigos de salida 0–3. Pruebas: `mng_test.sh` (el cliente) y `mng_proto_test.sh` (el protocolo, directo al puerto)

## 7. Registro de accesos (§1.8)
- [x] Log por conexión: fecha/hora, usuario, IP/puerto origen, destino (host/IP y puerto), resultado (código de reply)
- [x] Escritura del log sin bloquear el selector (buffer en memoria + escritura diferida)
- [x] Formato fácil de filtrar (p. ej. una línea por acceso, separador fijo)

## 8. [Segunda entrega] Disector de credenciales POP3 (§1.9)
> No aplica: el grupo se presenta en la primera fecha.

- [ ] Detectar tráfico POP3 (puerto 110 por defecto) en el estado COPY
- [ ] Parsear `USER` / `PASS` y verificar respuesta `+OK` / `-ERR` del servidor
- [x] Registrar credenciales (similar a ettercap): fecha, usuario del proxy, destino, user, pass (`credentials_log`; falta el disector)
- [ ] Respetar `-N` (deshabilitar disectores) y el toggle en runtime

## 9. Pruebas (§2.3, §3)
- [x] Unit tests con `check` para cada parser nuevo
- [ ] Pruebas funcionales con `curl` y `nc`; casos de error (destino caído, DNS inexistente, auth inválida). Los casos de error ya están automatizados en `socks_test.sh`; falta probar a mano con `nc`
  - [ ] `curl` y `nc -X 5 -x` a mano, con la salida para el informe (§7.2)
- [x] Pruebas de lecturas/escrituras parciales (clientes que mandan de a 1 byte)
- [x] Pruebas de integración: SOCKS de punta a punta y 500 clientes (`socks_test.sh`), administración (`mng_test.sh` para el cliente y `mng_proto_test.sh` para el protocolo) y cierre ante señales (`signals_test.sh`)
- [ ] Stress tests: máxima cantidad de conexiones simultáneas y degradación del throughput (resultados para el informe). Plan en `docs/pruebas-de-carga.md`:
  - [x] Planes de JMeter (`test/stress/jmeter/`: concurrencia, justicia, tasa, throughput)
  - [x] Entorno con tres network namespaces: generador, proxy y origen (§3 del plan): `test/stress/netns.sh`; muestreo del §6 del plan con `test/stress/observe.sh`
  - [ ] Generador propio (epoll o asyncio) si JMeter se satura antes que el proxy. En el escenario 1 no hizo falta (el tope fue `max_clients`); en el 2, JMeter no pasa de ~325 túneles/s y el proxy los sigue con 6 % de CPU: opcional, para medir su tope de túneles nuevos
  - [x] Origen y scripts de los escenarios 5 (backpressure) y 6 (DNS lento): `test/stress/origen.py`, `escenarios.py` y `escenarios.sh`
  - [ ] Correr los escenarios (el proxy ya hace túneles) y registrar lo del §6 del plan:
    - [x] Escenarios 5 y 6 con fases de 30 s (validan el arnés; evidencia en las auditorías del paso 6a)
    - [ ] Escenarios 5 y 6: las cinco corridas finales de 2 a 3 minutos, con calentamiento (regla 7 del plan): `test/stress/corridas-finales.sh`
    - [x] Escenarios 1 a 4 y 7 con JMeter: resultados en `pruebas-de-carga.md` §8 (R-61, R-62)
  - [x] Herramienta del escenario 6: solo scripts (JMeter no puede controlar el DNS); corregido en `pruebas-de-carga.md` §5
- [ ] Preparar casos de prueba propios para la demo (§3)

## 10. Entrega (§3)
> La preentrega ya se entregó. Lo pendiente de esta sección es para la entrega final, después de la
> devolución de la cátedra.

- [x] Preentrega entregada
- [ ] Informe en PDF con las secciones **en este orden**:
  1. Índice
  2. Descripción detallada de los protocolos y aplicaciones desarrolladas
  3. Problemas encontrados durante el diseño y la implementación
  4. Limitaciones de la aplicación
  5. Posibles extensiones
  6. Conclusiones
  7. Ejemplos de prueba
  8. Guía de instalación detallada y precisa
  9. Instrucciones para la configuración
  10. Ejemplos de configuración y monitoreo
  11. Documento de diseño del proyecto (arquitectura)

  Se redacta en un Google Doc aparte (responsables en `docs/division-trabajo.md` §3); el §3 sale de `docs/registro-problemas.md`.
- [x] README en la raíz: ubicación de los materiales, cómo compilar, ubicación de los artefactos, cómo ejecutarlos y sus opciones
- [x] Completar el legajo de Antonio Serrano en el README
- [x] `make` compila sin warnings desde un árbol limpio (se corrigió el `-Wsign-compare` de `src/lib/src/parser.c`). Repetirlo con un `git clone` al generar el tarball
- [ ] Cualquier librería/fragmento de terceros aprobado en el foro de la cátedra (§2.8) y atribuido
- [ ] Tarball de la entrega final generado a partir de un `git clone` (incluye historia) y subido a Campus
- [ ] Antes de entregar, cada uno explica a los demás el módulo de otro (defensa, `docs/division-trabajo.md` §7)
