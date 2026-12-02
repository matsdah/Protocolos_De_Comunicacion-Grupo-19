# Informe — Proxy SOCKSv5

**Trabajo Práctico Especial — Protocolos de Comunicación (ITBA), 2º cuatrimestre 2026**

Grupo X: Santi (A, núcleo de E/S) · Tony (B, protocolo SOCKS) · Mats (C, administración, métricas y
registro)

Fecha de entrega: _completar_

<!--
CÓMO USAR ESTA PLANTILLA

- Las secciones van en el orden que exige el enunciado (§3.a); no reordenarlas.
- Entre paréntesis está quién escribe cada parte: quien implementó esa funcionalidad
  (docs/division-trabajo.md §1 y §4). El responsable de la sección (§3 de ese documento)
  unifica el estilo y revisa que no falte nada.
- Los comentarios como este son guías: dicen qué poner y de dónde sacarlo. No se ven en el
  PDF, pero conviene borrarlos al terminar cada parte.
- Mucho ya está escrito en docs/: decisiones.md, contratos.md, protocolo-mng.txt y
  pruebas-de-carga.md. Resumir y citar; no copiar entero.
- Para generar el PDF: pandoc docs/informe.md -o informe.pdf (requiere LaTeX).
-->

---

## 1. Índice (Mats)

<!-- Actualizar al final, cuando estén todas las secciones. -->

1. Índice
2. Descripción detallada de los protocolos y aplicaciones desarrolladas
3. Problemas encontrados durante el diseño y la implementación
4. Limitaciones de la aplicación
5. Posibles extensiones
6. Conclusiones
7. Ejemplos de prueba
8. Guía de instalación
9. Instrucciones para la configuración
10. Ejemplos de configuración y monitoreo
11. Documento de diseño del proyecto

---

## 2. Descripción detallada de los protocolos y aplicaciones desarrolladas (Tony y Mats)

<!-- Tony coordina 2.1 y 2.2; Mats coordina 2.3 a 2.7. -->

### 2.1. Aplicaciones entregadas (Santi)

<!--
Qué se entrega y para qué sirve cada cosa: bin/socks5d (proxy + servidor de administración en el
mismo proceso) y bin/client (cliente de administración). Una figura simple: cliente SOCKS → proxy →
origen, y administrador → cliente → puerto de administración.
-->

#### 2.1.1. Línea de comandos del servidor (Santi)

<!--
Opciones -l -L -p -P -u -N -h -v, valores por defecto y por qué "::" escucha IPv4 e IPv6
(decisiones.md, decisión 9). Seguir las convenciones POSIX (enunciado §2.4).
-->

### 2.2. Proxy SOCKSv5 (Tony)

<!-- Explicar el protocolo tal como lo implementamos, no copiar el RFC. -->

#### 2.2.1. Saludo y negociación del método (Tony)

<!--
RFC 1928 §3. Métodos soportados: 0x02 obligatorio y 0x00 configurable en caliente; si el cliente
ofrece ambos se elige 0x02. GSSAPI no (0xFF). decisiones.md §2, decisión 3.
-->

#### 2.2.2. Autenticación usuario/contraseña (Tony)

<!-- RFC 1929: formato del mensaje, respuesta, qué pasa con credenciales inválidas. -->

#### 2.2.3. Pedido CONNECT y tipos de dirección (Tony)

<!-- ATYP IPv4, IPv6 y FQDN. BIND y UDP ASSOCIATE responden 0x07. -->

#### 2.2.4. Resolución de nombres sin bloquear (Tony)

<!--
Pool de 32 hilos para getaddrinfo, aviso al selector, retención del fd mientras resuelve y por qué
(decisiones.md, decisión 5; contratos.md §5).
-->

#### 2.2.5. Conexión al origen con reintentos (Tony)

<!-- Varias IPs en orden, 5 s por intento y 20 s en total (decisión 13). connect no bloqueante. -->

#### 2.2.6. Códigos de respuesta (Tony)

<!--
Tabla errno → REP y la comparación con microsocks, Tor y go-socks5 (decisión 14). BND.ADDR y
BND.PORT. Cierre dentro de los 10 s del RFC (estado LINGER, decisión 22).
-->

#### 2.2.7. Destinos prohibidos (Tony)

<!-- No permitir llegar al puerto de administración a través del proxy (decisión 15). -->

#### 2.2.8. Túnel: copia, backpressure y cierre parcial (Santi)

<!--
Estado COPY: buffers por sentido, dejar de leer cuando el otro lado no consume, shutdown(SHUT_WR)
al recibir EOF (decisiones.md §3).
-->

### 2.3. Protocolo de administración SOCKS5-ADMIN (Mats)

<!--
Resumen de docs/protocolo-mng.txt, que va completo como anexo o referenciado:
- por qué TCP y texto (decisión 1, docs/notas-diseno-protocolo.txt);
- formato de líneas y respuestas, listas con dot-stuffing;
- estados AUTORIZACIÓN → TRANSACCIÓN y diagrama;
- tabla de comandos y de códigos de error;
- plazos y límites; seguridad.
-->

### 2.4. Servidor de administración (Mats)

<!--
Cómo atiende las sesiones dentro del mismo selector sin bloquear: un comando por vez, backpressure,
líneas largas, 16 sesiones y BUSY, plazos (src/server/mng.c). Separación mng (E/S) / mng_cmd
(intérprete), igual que conn / parsers.
-->

### 2.5. Cliente de administración (Mats)

<!--
Uso interactivo y con la entrada redirigida, poll() sobre stdin y socket, códigos de salida 0/1/2,
credenciales por entorno (decisiones 2 y 8).
-->

### 2.6. Usuarios (Mats)

<!-- Validación, en memoria y sin persistencia, borrar un usuario conectado (decisiones 7 y 18). -->

### 2.7. Métricas (Mats)

<!--
Qué se mide y la definición exacta de cada métrica (decisión 16, protocolo-mng.txt §4.2). Un solo
lugar de llamada por métrica (contratos.md §8) y por qué.
-->

### 2.8. Registro de acceso (Mats)

<!--
Formato de access.log (contratos.md §8), por qué una línea al conectar y otra al cerrar, escapado
contra falsificación, buffer en memoria volcado por vuelta (decisión 17). Ejemplo: "llega una queja,
¿quién se conectó a tal sitio y cuándo?" (enunciado §1.8) resuelto con grep/awk.
-->

### 2.9. [Segunda entrega] Captura de credenciales POP3 (Tony, Santi y Mats)

#### 2.9.1. Detección y enganche en el túnel (Santi)

<!-- Activación por puerto 110, enganche en copy.c (decisión 19). -->

#### 2.9.2. Análisis de USER/PASS y respuestas (Tony)

<!-- Parser que tolera comandos partidos en varias lecturas; +OK / -ERR. -->

#### 2.9.3. Registro de credenciales y activación (Mats)

<!-- credentials.log (0600, formato en contratos.md §8), -N y activación en caliente. -->

---

## 3. Problemas encontrados durante el diseño y la implementación (Tony, con aportes de todos)

<!--
Para cada problema: qué pasó, cómo se detectó y cómo se resolvió. Buen material:
contratos.md §1 (lo que encontró el prototipo) y decisiones.md §7 (bugs del código provisto).
-->

### 3.1. Código provisto por la cátedra (Santi)

<!--
selector.c: deadlock con el mutex, selector_thread y TSan, conf global, F_GETFD/F_GETFL; stm sin
evento de plazo; stm.h definía una variable global (fallaba al enlazar con GCC ≥ 10).
-->

### 3.2. Núcleo de E/S y concurrencia (Santi)

<!-- Límite de select, cambio a epoll, eventos viejos, límite de descriptores, cierre ordenado. -->

### 3.3. Protocolo SOCKS (Tony)

<!-- Bytes sobrantes entre mensajes, retención del fd durante el DNS, RST al cerrar con datos sin leer. -->

### 3.4. Administración, métricas y registro (Mats)

<!--
Respuestas sin memoria acotada con un cliente que no lee (se atiende un comando por vez), cliente
que cierra su escritura con comandos pendientes, texto ASCII del protocolo, plazos que no deben
intercalarse en una respuesta, autenticación JMeter/Java pendiente de verificar.
-->

---

## 4. Limitaciones de la aplicación (los tres)

<!-- Cada uno las de su área. Una oración por limitación: qué no hace y por qué se aceptó. -->

### 4.1. Núcleo de E/S (Santi)

<!-- Solo Linux (epoll); máximo de clientes según descriptores (decisión 20); plazos con 1 s de resolución. -->

### 4.2. Protocolo SOCKS (Tony)

<!-- Sin GSSAPI, BIND ni UDP ASSOCIATE; 32 consultas DNS lentas demoran otros FQDN. -->

### 4.3. Administración, métricas y registro (Mats)

<!--
Sin cifrado (acceso remoto con túnel SSH); usuarios en texto plano y sin persistencia; métricas
volátiles; 3 intentos por conexión no impiden la fuerza bruta con muchas conexiones; si el disco se
llena a mitad de una línea, queda cortada (log_buffer.h).
-->

### 4.4. Captura de credenciales (Tony y Mats)

<!-- Solo puerto 110; no ve STLS ni POP3S (cifrados). -->

---

## 5. Posibles extensiones (los tres)

### 5.1. Núcleo de E/S (Santi)

<!-- Ej.: varios hilos de selector, ajustes de rendimiento según las pruebas de carga. -->

### 5.2. Protocolo SOCKS (Tony)

<!-- Ej.: BIND, UDP ASSOCIATE, GSSAPI, resolución asíncrona sin hilos. -->

### 5.3. Administración, métricas y registro (Mats)

<!--
Ej.: TLS en la administración, persistencia y hash de contraseñas, métricas por usuario, rotación de
registros, más comandos (desconectar un usuario, ver conexiones activas).
-->

### 5.4. Captura de credenciales (Tony y Mats)

<!-- Ej.: más protocolos (FTP, HTTP Basic, IMAP), detección por contenido. -->

---

## 6. Conclusiones (los tres)

<!--
Una conclusión general acordada entre los tres, más un párrafo de cada uno sobre lo aprendido en su
área. Incluir la conclusión de las pruebas de carga con su evidencia (pruebas-de-carga.md §7).
-->

### 6.1. Conclusión general (los tres)

### 6.2. Núcleo de E/S (Santi)

### 6.3. Protocolo SOCKS (Tony)

### 6.4. Administración, métricas y registro (Mats)

---

## 7. Ejemplos de prueba (Tony y Santi)

### 7.1. Tests unitarios (los tres, cada uno los de sus módulos)

<!-- Cómo correrlos (make test, make SAN=1) y qué cubre cada suite. -->

- Librerías de la cátedra (Santi)
- Parsers y handshake (Tony)
- users, metrics, access_log, credentials_log, mng_cmd (Mats)

### 7.2. Pruebas funcionales del proxy (Tony)

<!--
curl --socks5 y --socks5-hostname con IPv4, IPv6 y FQDN; nc; cada código de error; destino caído,
nombre inexistente, credenciales inválidas, envío de a 1 byte, cierre parcial. Comando + salida.
-->

### 7.3. Pruebas de la administración (Mats)

<!--
test/integration/mng_test.sh: qué verifica y su salida. Ejemplos con nc para pipelining, líneas
largas y plazo de autenticación.
-->

### 7.4. Pruebas de carga (Santi, con análisis de los tres)

<!--
Responde las preguntas del enunciado (§2.3): máxima cantidad de conexiones simultáneas y cómo se
degrada el throughput. Seguir pruebas-de-carga.md:
- entorno (namespaces, CPU, kernel, ulimit, flags de compilación);
- por escenario: curvas con y sin proxy, p99, errores, CPU del proxy;
- contraste con METRICS (test/stress/README.md);
- conclusión con evidencia: "el límite fue X porque…".
Los planes de JMeter los escribió Mats; los scripts de los escenarios 5 y 6, Tony.
-->

#### 7.4.1. Escenario 1: máximo de conexiones simultáneas (Santi)

#### 7.4.2. Escenario 2: túneles nuevos por segundo (Santi)

#### 7.4.3. Escenario 3: degradación del throughput (Santi)

#### 7.4.4. Escenario 4: justicia (Santi)

#### 7.4.5. Escenarios 5 y 6: backpressure y DNS lento (Tony)

#### 7.4.6. Escenario 7: fugas en una hora (Santi)

---

## 8. Guía de instalación detallada y precisa (Santi)

<!--
Paso a paso desde un clon limpio: dependencias (build-essential, pkg-config, check), make, dónde
quedan los binarios (bin/), make test. Aclarar que no compila nativo en Windows (usar WSL).
-->

---

## 9. Instrucciones para la configuración (Mats)

<!--
- Configuración al arrancar: opciones de línea de comandos (referir a 2.1.1), variables
  SOCKS5_ADMIN_USER / SOCKS5_ADMIN_PASS, archivos que escribe (access.log, credentials.log).
- Configuración en caliente: cliente de administración, CONFIG / SET, tabla de opciones con
  límites y cuándo hace efecto cada una (config.h), ADDUSER / DELUSER / PASSWD.
-->

---

## 10. Ejemplos de configuración y monitoreo (Mats)

<!--
Sesiones reales copiadas de la terminal (comando + salida), por ejemplo:
- arrancar con usuarios y credenciales de administrador;
- sesión interactiva: METRICS, USERS, ADDUSER, SET;
- automatización: printf 'METRICS\n' | ./bin/client, y un script que toma métricas cada N s;
- buscar en access.log quién se conectó a un sitio y cuándo.
-->

---

## 11. Documento de diseño del proyecto (Santi)

<!-- Basado en contratos.md. Diagramas: capas, estados de una conexión, vida de una conexión. -->

### 11.1. Arquitectura y capas (Santi)

<!-- lib / shared / server / client y cómo el Makefile impide dependencias indebidas (contratos.md §2). -->

### 11.2. Módulos y responsabilidades (Santi)

<!-- Quién hace qué en una conexión (contratos.md §3). -->

### 11.3. Máquina de estados de una conexión (Santi y Tony)

<!-- Tabla de estados, intereses y plazos; bytes sobrantes (contratos.md §4). -->

### 11.4. Multiplexado, memoria e hilos (Santi)

<!-- selector/epoll (§10), vida de una conexión y references (§5), memoria (§6), hilos (§7). -->

### 11.5. Arranque y cierre (Santi)

<!-- Orden y por qué (contratos.md §9); señales (decisión 12). -->

### 11.6. Administración, métricas y registro (Mats)

<!--
mng / mng_cmd / users / metrics / log_buffer / access_log y cómo se conectan con el resto; un solo
lugar de llamada por métrica y por línea de registro (contratos.md §8).
-->

---

## Anexo A. Especificación del protocolo de administración (Mats)

<!-- Incluir docs/protocolo-mng.txt o referenciarlo con su ruta en el repositorio. -->

## Anexo B. Código de terceros (Mats)

<!-- Librerías de la cátedra con su atribución (README, "Código de terceros"). -->
