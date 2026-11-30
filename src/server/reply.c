#include "reply.h"

/* STUB(Tony): todo error es 0x01 y no escribe la respuesta. */

enum socks_reply
reply_from_errno(int err) {
    (void)err;
    return SOCKS_REPLY_GENERAL_FAILURE;
}

enum socks_reply
reply_from_gai(int err) {
    (void)err;
    return SOCKS_REPLY_GENERAL_FAILURE;
}

bool
reply_marshall(buffer *b, enum socks_reply code, const struct sockaddr *bound) {
    (void)b;
    (void)code;
    (void)bound;
    return false;
}
