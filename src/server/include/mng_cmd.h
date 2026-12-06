#ifndef MNG_CMD_H
#define MNG_CMD_H

#include <stdbool.h>
#include <stddef.h>

/**
 * mng_cmd.h - intérprete del protocolo de administración. Dueño: Mats.
 *
 * Recibe líneas ya separadas y agrega las respuestas a una salida en memoria. No
 * toca sockets: mng.c hace toda la E/S. Así el protocolo se prueba sin red, igual
 * que los parsers del handshake.
 *
 * El protocolo está en docs/protocolo-mng.txt.
 */

/** intentos de AUTH por sesión antes de cerrarla */
#define MNG_CMD_AUTH_ATTEMPTS 3

/** tope de la salida pendiente de una sesión: protege de un USERS gigante */
#define MNG_CMD_OUT_MAX (4 * 1024 * 1024)

/** respuestas en memoria, pendientes de enviar. Crece sola hasta MNG_CMD_OUT_MAX */
struct mng_cmd_out {
    char  *data;
    size_t len;
    size_t cap;
    /** no se pudo agregar algo: la sesión debe cerrarse */
    bool   failed;
};

/** agrega bytes. Si no hay memoria o se pasa del tope marca `failed` y retorna false */
bool mng_cmd_out_append(struct mng_cmd_out *out, const char *data, size_t len);
/** descarta los primeros `n` bytes, ya enviados */
void mng_cmd_out_consume(struct mng_cmd_out *out, size_t n);
void mng_cmd_out_free(struct mng_cmd_out *out);

enum mng_cmd_state {
    MNG_CMD_AUTHORIZATION,
    MNG_CMD_TRANSACTION,
};

struct mng_cmd_session {
    enum mng_cmd_state state;
    unsigned           failures;
    /** credenciales del administrador: deben vivir más que la sesión */
    const char        *admin_user;
    const char        *admin_pass;
};

enum mng_cmd_result {
    /** seguir atendiendo */
    MNG_CMD_CONTINUE,
    /** enviar lo pendiente y cerrar (QUIT, intentos agotados, sin memoria) */
    MNG_CMD_CLOSE,
};

void mng_cmd_session_init(struct mng_cmd_session *s, const char *admin_user,
                          const char *admin_pass);

/** agrega el saludo "+OK SOCKS5-ADMIN <versión>" */
void mng_cmd_greeting(struct mng_cmd_out *out);

/**
 * Interpreta una línea sin su fin de línea. Puede contener cualquier byte: viene
 * de la red y se trata por largo. Agrega exactamente una respuesta.
 */
enum mng_cmd_result mng_cmd_execute(struct mng_cmd_session *s, const char *line, size_t len,
                                    struct mng_cmd_out *out);

/** agrega "-ERR <código> <texto>". Para lo que mng.c envía sin comando (BUSY, TIMEOUT…) */
void mng_cmd_error(struct mng_cmd_out *out, const char *code, const char *text);

#endif
