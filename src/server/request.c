#include "request.h"

/* STUB(Tony): todo mensaje es inválido. */

void
request_parser_init(struct request_parser *p, struct socks_request *out) {
    *p = (struct request_parser) { .out = out };
}

enum parse_status
request_parser_consume(struct request_parser *p, buffer *b) {
    (void)b;
    p->error = SOCKS_REPLY_GENERAL_FAILURE;
    return PARSE_ERROR;
}
