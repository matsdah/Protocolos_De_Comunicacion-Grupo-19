#ifndef MNG_CONN_H
#define MNG_CONN_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

/**
 * mng_conn.h - conexión y lectura por líneas del cliente. Dueño: Mats.
 *
 * El cliente es un programa interactivo de un solo usuario: puede bloquear. La
 * restricción de E/S no bloqueante es del servidor.
 */

/**
 * Se conecta por TCP a `host` (IP o nombre), probando cada dirección que resuelva.
 * Retorna el descriptor, o -1 explicando el error por stderr.
 */
int mng_conn_connect(const char *host, unsigned short port);

/** envía `line` seguida de CRLF, completa. Retorna false si falla el envío */
bool mng_conn_send_line(int fd, const char *line);

/** buffer de entrada que separa líneas terminadas en LF (con o sin CR) */
#define MNG_CONN_READER_SIZE 8192

struct mng_conn_reader {
    char   buf[MNG_CONN_READER_SIZE];
    size_t len;
    /** se está descartando una línea que no entraba, hasta su LF */
    bool   discarding;
};

enum mng_conn_line {
    /** hay una línea en `out` */
    MNG_CONN_LINE,
    /** no hay una línea completa todavía */
    MNG_CONN_NONE,
    /** se descartó una línea más larga que `cap` */
    MNG_CONN_TOO_LONG,
};

/** lee lo disponible de `fd`. Retorna lo que retorna read(): 0 es EOF */
ssize_t mng_conn_fill(struct mng_conn_reader *r, int fd);

/** extrae la próxima línea sin su fin de línea, terminada en cero */
enum mng_conn_line mng_conn_next(struct mng_conn_reader *r, char *out, size_t cap);

#endif
