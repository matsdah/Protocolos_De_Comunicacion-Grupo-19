#include "metrics.h"

#include <string.h>

/* STUB(Mats): no cuenta nada. */

void
metrics_init(void) {
}

void
metrics_conn_opened(void) {
}

void
metrics_conn_closed(void) {
}

void
metrics_tunnel_opened(void) {
}

void
metrics_tunnel_closed(void) {
}

void
metrics_bytes(enum direction dir, uint64_t n) {
    (void)dir;
    (void)n;
}

void
metrics_auth_failed(void) {
}

void
metrics_reply(enum socks_reply code) {
    (void)code;
}

void
metrics_log_lost(uint64_t lines) {
    (void)lines;
}

void
metrics_get(struct metrics_snapshot *out) {
    memset(out, 0, sizeof(*out));
}
