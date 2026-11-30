#include "auth.h"

/* STUB(Tony): todo mensaje es inválido. */

void
auth_parser_init(struct auth_parser *p) {
    *p = (struct auth_parser) { 0 };
}

enum parse_status
auth_parser_consume(struct auth_parser *p, buffer *b) {
    (void)p;
    (void)b;
    return PARSE_ERROR;
}

bool
auth_marshall(buffer *b, bool success) {
    (void)b;
    (void)success;
    return false;
}
