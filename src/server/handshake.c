#include "handshake.h"

#include "conn.h"

/* STUB(Tony): todo handshake falla. */

void
hello_read_init(struct conn *c) {
    (void)c;
}

unsigned
hello_read_process(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

unsigned
hello_write_done(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

void
auth_read_init(struct conn *c) {
    (void)c;
}

unsigned
auth_read_process(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

unsigned
auth_write_done(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

void
request_read_init(struct conn *c) {
    (void)c;
}

unsigned
request_read_process(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

unsigned
resolve_done(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

unsigned
resolve_timeout(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

unsigned
handshake_succeed(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

unsigned
handshake_fail(struct conn *c, enum socks_reply code) {
    (void)c;
    (void)code;
    return CONN_ERROR;
}

unsigned
reply_write_done(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}
