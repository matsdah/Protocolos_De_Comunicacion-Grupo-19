#ifndef MNG_CONN_H
#define MNG_CONN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mng_proto.h"

/**
 * mng_conn.h - transporte del cliente de administración. Dueño: Mats.
 *
 * Socket no bloqueante y poll (decisión 8): connect con EINPROGRESS y SO_ERROR, envíos y
 * lecturas parciales según POLLOUT y POLLIN. Todas las operaciones comparten un único
 * vencimiento, en milisegundos de CLOCK_MONOTONIC, fijado al abrir: la sesión entera
 * (conexión, saludo, AUTH, comando y QUIT) tiene un solo plazo, no uno por etapa. El
 * vencimiento se mira en cada vuelta, también cuando la E/S avanza sin esperar: una línea que
 * ya estaba en el buffer no se entrega con el plazo vencido.
 *
 * Las líneas del servidor se validan como pide el protocolo (§2.1): terminadas en CRLF, de
 * MNG_LINE_MAX bytes como máximo y solo con bytes 0x20 a 0x7E.
 */

enum mng_conn_status {
    MNG_CONN_OK,
    /** venció el plazo de la sesión */
    MNG_CONN_TIMEOUT,
    /** el servidor cerró la conexión (o la reinició) */
    MNG_CONN_CLOSED,
    /** error del sistema; el detalle queda en mng_conn.err */
    MNG_CONN_ERROR,
    /** una línea del servidor superó MNG_LINE_MAX, contando el fin de línea */
    MNG_CONN_TOO_LONG,
    /** una línea del servidor sin CRLF, o con bytes fuera de 0x20 a 0x7E (un NUL, por ejemplo) */
    MNG_CONN_INVALID,
};

struct mng_conn {
    int     fd;
    /** vencimiento de la sesión, en ms de CLOCK_MONOTONIC */
    int64_t deadline;
    /** errno del último MNG_CONN_ERROR */
    int     err;
    /** bytes recibidos que todavía no forman una línea completa */
    char    in[MNG_LINE_MAX];
    size_t  in_len;
};

/** milisegundos de CLOCK_MONOTONIC */
int64_t mng_conn_now_ms(void);

/** true si venció el plazo de la sesión */
bool mng_conn_expired(const struct mng_conn *c);

/**
 * Se conecta a `addr`, una IPv4 o IPv6 numérica (no consulta el DNS), con un socket no
 * bloqueante. El plazo de la sesión vence en `deadline`.
 */
enum mng_conn_status mng_conn_open(struct mng_conn *c, const char *addr, unsigned short port,
                                   int64_t deadline);

/** envía `line` seguida de CRLF, completa, aunque el socket acepte de a partes */
enum mng_conn_status mng_conn_send_line(struct mng_conn *c, const char *line);

/** lee la próxima línea sin su CRLF y la deja en `out`, terminada en cero */
enum mng_conn_status mng_conn_read_line(struct mng_conn *c, char *out, size_t cap);

void mng_conn_close(struct mng_conn *c);

/** descripción para mostrar, en castellano */
const char *mng_conn_strerror(const struct mng_conn *c, enum mng_conn_status st);

#endif
