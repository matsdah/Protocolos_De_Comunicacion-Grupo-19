#include "fd_limits.h"

#include "config.h"

/* STUB(Santi): falta setrlimit y la fórmula. */

unsigned
fd_limits_init(void) {
    return CONFIG_CLIENTS_REQUIRED;
}
