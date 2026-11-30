#include "hello.h"

/* STUB(Tony): todo mensaje es inválido. */

void
hello_parser_init(struct hello_parser *p) {
    *p = (struct hello_parser) { 0 };
}

enum parse_status
hello_parser_consume(struct hello_parser *p, buffer *b) {
    (void)p;
    (void)b;
    return PARSE_ERROR;
}

enum socks_method
hello_select_method(const struct hello_parser *p, bool allow_no_auth) {
    (void)p;
    (void)allow_no_auth;
    return SOCKS_METHOD_NO_ACCEPTABLE;
}

bool
hello_marshall(buffer *b, enum socks_method method) {
    (void)b;
    (void)method;
    return false;
}
