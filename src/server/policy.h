#ifndef POLICY_H
#define POLICY_H

#include <stdbool.h>
#include <sys/socket.h>

/**
 * policy.h - destinos prohibidos (decisión 15). Dueño: Tony.
 *
 * Hoy la única regla es no permitir que un usuario del proxy llegue a la propia
 * administración, que confía en escuchar solo en loopback.
 */

/** registra dónde escucha la administración. La llama main.c después del bind */
void policy_set_management(const struct sockaddr *addr);

/**
 * Indica si se permite conectarse a `dst` (IP ya resuelta). Se consulta para CADA
 * candidata, no para el nombre: un FQDN puede resolver a 127.0.0.1.
 *
 * Se rechaza si el puerto es el de administración y la IP:
 *   - es la misma, normalizada (contempla ::ffff:127.0.0.1), o
 *   - es 0.0.0.0 o ::, que al conectar equivalen a loopback, o
 *   - es local y la administración escucha en todas las interfaces.
 */
bool policy_allows(const struct sockaddr *dst);

#endif
