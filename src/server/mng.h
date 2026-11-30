#ifndef MNG_H
#define MNG_H

#include <stdbool.h>
#include <stdint.h>

#include "selector.h"

/**
 * mng.h - servidor de administración. Dueño: Mats. Lo usa main.c (Santi).
 *
 * Corre en el mismo selector que el proxy: ningún comando puede bloquear.
 */

/**
 * Lee las credenciales del entorno (mng_proto.h) y registra el socket pasivo.
 * Retorna false, explicando por stderr, si faltan (decisión 2) o falla el registro.
 * El descriptor sigue siendo de quien llama.
 */
bool mng_init(fd_selector s, int listener_fd);

/** deja de aceptar sesiones. Las abiertas siguen. Se puede llamar más de una vez */
void mng_stop_accepting(void);

/** cierra las sesiones vencidas. Una vez por vuelta */
void mng_tick(int64_t now_ms);

/** cierra todas las sesiones. Llamar antes de selector_destroy() */
void mng_destroy(void);

#endif
