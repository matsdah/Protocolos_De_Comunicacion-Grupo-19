#ifndef REPLY_H
#define REPLY_H

#include <stdbool.h>
#include <sys/socket.h>

#include "buffer.h"
#include "socks5.h"

/**
 * reply.h - respuesta al pedido y mapeo de errores (decisión 14). Dueño: Tony.
 */

/** de un error de socket(), connect() o SO_ERROR */
enum socks_reply reply_from_errno(int err);

/** de un error de getaddrinfo() (EAI_*) */
enum socks_reply reply_from_gai(int err);

/**
 * Escribe la respuesta completa. `bound` es la dirección local de la conexión al
 * origen (getsockname); NULL escribe 0.0.0.0:0, lo que corresponde ante errores.
 * Retorna false si no hay lugar (no escribe nada).
 */
bool reply_marshall(buffer *b, enum socks_reply code, const struct sockaddr *bound);

#endif
