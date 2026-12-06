#ifndef DISSECTOR_H
#define DISSECTOR_H

#include <stddef.h>
#include <stdint.h>

#include "access_log.h"
#include "direction.h"

/**
 * dissector.h - captura de credenciales POP3 (decisión 19, segunda entrega). Dueño: Tony.
 *
 * Parser: Tony. Enganche en la copia: Santi. Registro (credentials_log.h): Mats.
 *
 * Se define ahora para que la copia tenga el enganche desde el principio. Hasta la
 * segunda entrega dissector_new() retorna NULL.
 */

/** estado de una conexión. Opaco */
struct dissector;

/**
 * Crea el analizador si corresponde. Retorna NULL si los disectores están apagados,
 * el puerto no es 110 o no hay memoria: el túnel funciona igual. Copia de `info` lo
 * que necesite.
 */
struct dissector *dissector_new(const struct access_info *info);

/** tolera NULL */
void dissector_destroy(struct dissector *d);

/**
 * Mira bytes del túnel, en orden y una sola vez, antes de enviarlos. Pueden llegar
 * partidos en cualquier punto. No los modifica, no bloquea y no puede hacer fallar
 * al túnel. Tolera `d` NULL.
 */
void dissector_feed(struct dissector *d, enum direction dir, const uint8_t *data, size_t n);

#endif
