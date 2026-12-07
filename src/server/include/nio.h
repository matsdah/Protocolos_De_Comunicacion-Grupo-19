#ifndef NIO_H
#define NIO_H

#include <stdbool.h>

/**
 * nio.h - utilidades de E/S no bloqueante. Dueño: Santi.
 *
 * Lo usan conn.c y copy.c (Santi) y mng.c (Mats).
 */

/**
 * La última recv/send no avanzó pero no hubo error: EAGAIN, EWOULDBLOCK o EINTR, que nunca
 * son errores (contratos.md §5). Llamarla enseguida, antes de que otra llamada cambie errno.
 */
bool nio_would_block(void);

#endif
