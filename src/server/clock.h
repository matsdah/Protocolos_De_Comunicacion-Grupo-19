#ifndef CLOCK_H
#define CLOCK_H

#include <stdint.h>

/**
 * clock.h - tiempo para plazos y duraciones. Dueño: Santi.
 *
 * Es monotónico: no salta si se ajusta la hora del sistema. Para la fecha de los
 * registros usar clock_gettime(CLOCK_REALTIME), nunca esto.
 */

/** milisegundos desde un punto arbitrario */
int64_t clock_now_ms(void);

#endif
