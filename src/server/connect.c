#include "connect.h"

#include "conn.h"

/* STUB(Tony): nunca conecta. */

void
connect_ctx_init(struct connect_ctx *ctx) {
    *ctx = (struct connect_ctx) { .last_error = SOCKS_REPLY_GENERAL_FAILURE };
}

void
connect_ctx_destroy(struct connect_ctx *ctx) {
    if(ctx->resolved != NULL) {
        freeaddrinfo(ctx->resolved);
        ctx->resolved = NULL;
    }
    ctx->next = NULL;
}

void
connect_ctx_set_literal(struct connect_ctx *ctx, const struct sockaddr *sa, socklen_t len) {
    (void)ctx;
    (void)sa;
    (void)len;
}

void
connect_ctx_set_resolved(struct connect_ctx *ctx, struct addrinfo *list) {
    ctx->resolved = list;
    ctx->next     = list;
}

unsigned
connect_start(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

unsigned
connect_ready(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}

unsigned
connect_timeout(struct conn *c) {
    (void)c;
    return CONN_ERROR;
}
