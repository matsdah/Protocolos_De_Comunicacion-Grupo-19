#ifndef LISTENER_H
#define LISTENER_H

#include <sys/socket.h>

/**
 * listener.h - sockets pasivos. Dueño: Santi. Lo usan el proxy y la administración.
 */

/**
 * Abre un socket TCP pasivo, no bloqueante y con SO_REUSEADDR.
 *
 * `addr` es una IP literal, IPv4 o IPv6. "::" acepta ambas familias (decisión 9) y,
 * si el sistema no tiene IPv6, usa 0.0.0.0. Si `bound` no es NULL deja ahí la
 * dirección en la que quedó escuchando.
 *
 * Retorna el descriptor, o -1 con errno.
 */
int listener_open(const char *addr, unsigned short port, struct sockaddr_storage *bound);

#endif
