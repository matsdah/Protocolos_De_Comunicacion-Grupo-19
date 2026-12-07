#ifndef COPY_H
#define COPY_H

#include <stdbool.h>

#include "direction.h"
#include "selector.h"

/**
 * copy.h - copia bidireccional del túnel. Dueño: Santi.
 *
 * Único estado que fija sus propios intereses en el selector, porque dependen de
 * cuánto hay en cada buffer:
 *
 *   leer de un lado     <=> no llegó su EOF y hay lugar en el buffer de ese sentido
 *   escribir en un lado <=> hay bytes en el buffer que va hacia él
 *
 * Con eso alcanza para el backpressure: si el destino no lee, el buffer se llena y
 * se deja de leer del origen.
 *
 * Escritura optimista: lo que se lee se intenta enviar en el mismo evento, sin esperar
 * el aviso de escritura. El interés de escritura se pide solo si quedó algo en el
 * buffer (envío parcial o EAGAIN). Los intereses se guardan para no repetir epoll_ctl
 * cuando no cambian.
 *
 * Cierre parcial: con EOF de un lado y el buffer de ese sentido vacío se hace
 * shutdown(SHUT_WR) del otro. Termina cuando pasó en los dos sentidos.
 *
 * Antes de leer hay que llamar a buffer_compact(): el buffer solo se compacta solo
 * cuando queda vacío, y sin eso puede informar que no hay lugar.
 */
struct conn;

struct copy_ctx {
    /** llegó el EOF del emisor de ese sentido */
    bool eof[DIR_COUNT];
    /** ya se hizo shutdown hacia el receptor de ese sentido */
    bool shut[DIR_COUNT];
    /** último interés fijado en el selector. Índice 0: cliente, 1: origen */
    fd_interest interest[DIR_COUNT];
};

/**
 * Comienza el túnel. Puede haber bytes en c->buf[DIR_C2O]: los que el cliente envió
 * sin esperar la respuesta. También puede haber llegado su EOF (c->client_eof).
 */
void copy_init(struct conn *c);

/** `fd` está listo. Retornan CONN_COPY, CONN_DONE o CONN_ERROR */
unsigned copy_read (struct conn *c, int fd);
unsigned copy_write(struct conn *c, int fd);

#endif
