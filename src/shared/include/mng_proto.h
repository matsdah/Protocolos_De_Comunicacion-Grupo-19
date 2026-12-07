#ifndef MNG_PROTO_H
#define MNG_PROTO_H

/**
 * mng_proto.h - constantes del protocolo de administración. Dueño: Mats.
 *
 * Único header que comparten servidor y cliente: todo lo que ambos
 * deben saber va acá, para que no puedan quedar desincronizados.
 *
 * El protocolo se especifica en docs/protocolo-mng.txt.
 */

/** versión que informa el saludo del servidor */
#define MNG_PROTO_VERSION "1"

/** saludo completo: "+OK SOCKS5-ADMIN 1" */
#define MNG_GREETING_NAME "SOCKS5-ADMIN"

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

/* ---- Comandos (sección 4). La palabra clave no distingue mayúsculas -------- */

#define MNG_CMD_AUTH    "AUTH"
#define MNG_CMD_METRICS "METRICS"
#define MNG_CMD_USERS   "USERS"
#define MNG_CMD_ADDUSER "ADDUSER"
#define MNG_CMD_DELUSER "DELUSER"
#define MNG_CMD_PASSWD  "PASSWD"
#define MNG_CMD_CONFIG  "CONFIG"
#define MNG_CMD_SET     "SET"
#define MNG_CMD_HELP    "HELP"
#define MNG_CMD_QUIT    "QUIT"

/* ---- Códigos de error: "-ERR <código> <texto>" (sección 5) ------------------ */

#define MNG_E_SYNTAX          "SYNTAX"
#define MNG_E_UNKNOWN_COMMAND "UNKNOWN_COMMAND"
#define MNG_E_AUTH_REQUIRED   "AUTH_REQUIRED"
#define MNG_E_AUTH_FAILED     "AUTH_FAILED"
#define MNG_E_BAD_STATE       "BAD_STATE"
#define MNG_E_LINE_TOO_LONG   "LINE_TOO_LONG"
#define MNG_E_USER_EXISTS     "USER_EXISTS"
#define MNG_E_USER_NOT_FOUND  "USER_NOT_FOUND"
#define MNG_E_USER_INVALID    "USER_INVALID"
#define MNG_E_NO_MEMORY       "NO_MEMORY"
#define MNG_E_UNKNOWN_OPTION  "UNKNOWN_OPTION"
#define MNG_E_INVALID_VALUE   "INVALID_VALUE"
#define MNG_E_OUT_OF_RANGE    "OUT_OF_RANGE"
#define MNG_E_BUSY            "BUSY"
#define MNG_E_TIMEOUT         "TIMEOUT"

#endif
