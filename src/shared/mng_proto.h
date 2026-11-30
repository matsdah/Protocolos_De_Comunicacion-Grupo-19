#ifndef MNG_PROTO_H
#define MNG_PROTO_H

/**
 * mng_proto.h - constantes del protocolo de administración.
 *
 * Dueño: Mats. Único header que comparten servidor y cliente: todo lo que ambos
 * deben saber va acá, para que no puedan quedar desincronizados.
 *
 * Los comandos se especifican en docs/protocolo-mng.txt (pendiente).
 */

/** versión que informa el saludo del servidor */
#define MNG_PROTO_VERSION "1"

/** largo máximo de una línea, incluido el "\r\n" */
#define MNG_LINE_MAX 1024

#define MNG_EOL "\r\n"

/** comienzo de las respuestas */
#define MNG_OK  "+OK"
#define MNG_ERR "-ERR"

/** línea que termina una respuesta de varias líneas */
#define MNG_END "."

/** valores por defecto: deben coincidir con args.c */
#define MNG_DEFAULT_ADDR "127.0.0.1"
#define MNG_DEFAULT_PORT 8080

/**
 * Variables de entorno con las credenciales del administrador (decisión 2).
 * Por línea de comandos quedarían visibles en `ps`.
 */
#define MNG_ENV_USER "SOCKS5_ADMIN_USER"
#define MNG_ENV_PASS "SOCKS5_ADMIN_PASS"

#endif
