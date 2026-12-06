/**
 * dissector.c - captura de credenciales POP3 (segunda entrega). Dueño: Tony.
 */
#include "dissector.h"

/** STUB(Tony): segunda entrega. */

struct dissector *
dissector_new(const struct access_info *info) {
    (void)info;
    return NULL;
}

void
dissector_destroy(struct dissector *d) {
    (void)d;
}

void
dissector_feed(struct dissector *d, enum direction dir, const uint8_t *data, size_t n) {
    (void)d;
    (void)dir;
    (void)data;
    (void)n;
}
