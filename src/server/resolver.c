#include "resolver.h"

/* STUB(Tony): sin pool; todo pedido se rechaza. */

bool
resolver_init(unsigned workers, unsigned queue_max) {
    (void)workers;
    (void)queue_max;
    return true;
}

void
resolver_destroy(void) {
}

enum resolver_status
resolver_submit(fd_selector s, int fd, const char *host, uint16_t port,
                struct resolver_job **job) {
    (void)s;
    (void)fd;
    (void)host;
    (void)port;
    *job = NULL;
    return RESOLVER_ERROR;
}

int
resolver_take(struct resolver_job **job, struct addrinfo **result) {
    *job    = NULL;
    *result = NULL;
    return EAI_FAIL;
}

bool
resolver_cancel(struct resolver_job **job) {
    *job = NULL;
    return true;
}
