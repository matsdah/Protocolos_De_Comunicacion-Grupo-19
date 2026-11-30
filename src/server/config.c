#include "config.h"

/* STUB(Santi): valores por defecto. Falta la tabla de opciones por nombre. */

static struct config current;

void
config_init(const struct socks5args *args, unsigned clients_ceiling) {
    current = (struct config) {
        .handshake_timeout_ms       = 10 * 1000,
        .dns_timeout_ms             = 10 * 1000,
        .connect_attempt_timeout_ms = 5 * 1000,
        .connect_total_timeout_ms   = 20 * 1000,
        .idle_timeout_ms            = 300 * 1000,
        .buffer_size                = 16 * 1024,
        .max_clients                = clients_ceiling,
        .allow_no_auth              = false,
        .dissectors_enabled         = args->disectors_enabled,
    };
}

const struct config *
config_get(void) {
    return &current;
}

enum config_status
config_set(const char *name, const char *value) {
    (void)name;
    (void)value;
    return CONFIG_UNKNOWN;
}

void
config_foreach(config_visitor visit, void *ctx) {
    (void)visit;
    (void)ctx;
}
