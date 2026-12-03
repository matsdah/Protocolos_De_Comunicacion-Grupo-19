# TODO — TP Especial 2026/2 (Proxy SOCKSv5)

Checklist de lo que falta para cumplir el [enunciado](docs/enunciado-2026-2-r0.txt).
Las referencias `§x.y` apuntan a las secciones del enunciado. Marcar con `[x]` al completar.

> **Requisitos de aprobación (§3):** material completo, solo librerías aprobadas, E/S **no bloqueante**
> correcta (lecturas, escrituras y `connect` por suscripción al selector) y manejo correcto de
> **lecturas/escrituras parciales**. No negociables.

---

## 0. Setup del equipo
- [ ] Todos con entorno Linux/WSL: `sudo apt install build-essential pkg-config check valgrind curl netcat-openbsd`
- [ ] Correr `make` y `make test` (los tests de la cátedra usan `check`) y verificar que pasan
- [ ] Pedir a la cátedra el parche `0002` (la numeración salta de 0001 a 0003; ver si falta algo)
- [x] Acordar estructura de carpetas (p. ej. `src/server/`, `src/client/`, `src/shared/`) y actualizar el `Makefile`
- [ ] Acordar convenciones: branches por feature, PRs/reviews, estilo de código, mensajes de commit
- [ ] Completar `version()` en `src/server/args.c` (grupo listo: 19; falta la licencia)

## 1. Núcleo SOCKSv5 — RFC 1928 (§1.1, §1.3, §1.4, §1.5, §2.2)
- [x] Parser `hello` (VER + NMETHODS + METHODS) usando `parser`/`buffer`, con tests
- [x] Respuesta de método elegido (0x00 / 0x02 / 0xFF si no hay método aceptable)
- [x] Parser `request` (VER, CMD, RSV, ATYP, DST.ADDR, DST.PORT) con ATYP IPv4, IPv6 y FQDN, con tests
- [x] Soportar `CMD = CONNECT`; responder `0x07 Command not supported` para BIND/UDP ASSOCIATE (`socks_test.sh`)
- [ ] Adaptar `catedra/ejemplo/socks5nio.c` a `src/` (máquina de estados con `stm` + `selector`)
- [x] `main.c` del servidor usando `args` (`-l -p -L -P -u -N -h -v`) y linkear `bin/socks5d` en el `Makefile`
- [x] Socket pasivo escuchando en IPv4 e IPv6 (dual-stack o dos sockets)
- [x] Resolución DNS sin bloquear el selector (`getaddrinfo` en un thread + `selector_notify_block`)
- [x] `connect` no bloqueante (`EINPROGRESS` → OP_WRITE → `getsockopt(SO_ERROR)`)
- [x] Si un FQDN resuelve a varias IPs, probar la siguiente cuando una falla (§1.4)
- [x] Reply con todos los códigos posibles mapeando `errno`/`getaddrinfo` (0x01–0x08) y BND.ADDR/BND.PORT (§1.5)
- [x] Estado COPY: reenvío bidireccional con buffers, respetando escrituras parciales y backpressure
- [x] Cierre ordenado: half-close (`shutdown`) cuando un extremo termina de enviar
- [ ] Probar con `curl --socks5 ...` y `curl --socks5-hostname ...` (IPv4, IPv6, FQDN)

## 2. Autenticación usuario/contraseña — RFC 1929 (§1.2)
- [x] Parser de sub-negociación (VER=0x01, ULEN, UNAME, PLEN, PASSWD), con tests
- [x] Estados AUTH_READ / AUTH_WRITE en la máquina de estados
- [x] Base de usuarios en memoria cargada desde `-u user:pass`
- [x] Alta/baja/modificación de usuarios en runtime (ver §5)

## 3. Concurrencia, performance y robustez (§1.1, §2.3)
- [x] Soportar ≥ 500 clientes simultáneos (`epoll`; prueba: `test_scale` en `conn_test.c`, 600 túneles)
- [x] Timeouts para conexiones inactivas / handshakes colgados (plazos por estado en `conn.c`)
- [ ] Pool de estructuras de conexión (ya presente en el ejemplo)
- [x] Manejo de señales (SIGTERM/SIGINT → cierre limpio; ignorar SIGPIPE). Prueba: `test/integration/signals_test.sh`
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

## 6. Cliente de monitoreo/configuración (§2.5, §2.7)
- [x] Aplicación cliente en C11 que implemente el protocolo de §5
- [x] Argumentos de línea de comandos uniformes con el servidor y según POSIX Utility Conventions (§2.4)
- [x] Linkear `bin/client` en el `Makefile`

## 7. Registro de accesos (§1.8)
- [x] Log por conexión: fecha/hora, usuario, IP/puerto origen, destino (host/IP y puerto), resultado (código de reply)
- [x] Escritura del log sin bloquear el selector (buffer en memoria + escritura diferida)
- [x] Formato fácil de filtrar (p. ej. una línea por acceso, separador fijo)

## 8. [Segunda entrega] Disector de credenciales POP3 (§1.9)
- [ ] Detectar tráfico POP3 (puerto 110 por defecto) en el estado COPY
- [ ] Parsear `USER` / `PASS` y verificar respuesta `+OK` / `-ERR` del servidor
- [x] Registrar credenciales (similar a ettercap): fecha, usuario del proxy, destino, user, pass (`credentials_log`; falta el disector)
- [ ] Respetar `-N` (deshabilitar disectores) y el toggle en runtime

## 9. Pruebas (§2.3, §3)
- [x] Unit tests con `check` para cada parser nuevo
- [ ] Pruebas funcionales con `curl`, `nc`, `proxychains`; casos de error (destino caído, DNS inexistente, auth inválida)
- [x] Pruebas de lecturas/escrituras parciales (clientes que mandan de a 1 byte)
- [ ] Stress tests: máxima cantidad de conexiones simultáneas y degradación del throughput (resultados para el informe)
- [ ] Preparar casos de prueba propios para la demo (§3)

## 10. Entrega (§3)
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
- [ ] README en la raíz: ubicación de los materiales, cómo compilar, ubicación de los artefactos, cómo ejecutarlos y sus opciones
- [ ] `make` compila limpio desde un clon nuevo
- [ ] Cualquier librería/fragmento de terceros aprobado en el foro de la cátedra (§2.8) y atribuido
- [ ] Tarball generado a partir de un `git clone` (incluye historia) y subido a Campus
