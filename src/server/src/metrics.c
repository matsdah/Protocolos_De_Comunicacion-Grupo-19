/**
 * metrics.c - contadores. Dueño: Mats.
 */
#include "metrics.h"

#include <string.h>

#include "clock.h"

/** contadores vigentes. uptime_ms se calcula al pedirlos */
static struct metrics_snapshot counters;
static int64_t                 started_ms;

void
metrics_init(void) {
    memset(&counters, 0, sizeof(counters));
    started_ms = clock_now_ms();
}

void
metrics_conn_opened(void) {
    counters.conns_total++;
    counters.conns_current++;
    if(counters.conns_current > counters.conns_peak) {
        counters.conns_peak = counters.conns_current;
    }
}

void
metrics_conn_closed(void) {
    // Nunca negativo: un cierre de más sería un error de quien llama, no un número.
    if(counters.conns_current > 0) {
        counters.conns_current--;
    }
}

void
metrics_tunnel_opened(void) {
    counters.tunnels_total++;
    counters.tunnels_current++;
}

void
metrics_tunnel_closed(void) {
    if(counters.tunnels_current > 0) {
        counters.tunnels_current--;
    }
}

void
metrics_bytes(enum direction dir, uint64_t n) {
    if((unsigned)dir < DIR_COUNT) {
        counters.bytes[dir] += n;
    }
}

void
metrics_auth_failed(void) {
    counters.auth_failed++;
}

void
metrics_reply(enum socks_reply code) {
    if((unsigned)code < SOCKS_REPLY_COUNT) {
        counters.replies[code]++;
    }
}

void
metrics_log_lost(uint64_t lines) {
    counters.log_lost += lines;
}

void
metrics_get(struct metrics_snapshot *out) {
    *out = counters;
    const int64_t elapsed = clock_now_ms() - started_ms;
    out->uptime_ms = elapsed > 0 ? (uint64_t)elapsed : 0;
}
