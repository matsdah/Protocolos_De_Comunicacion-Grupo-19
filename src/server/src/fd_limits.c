/**
 * fd_limits.c - límite de descriptores y de clientes. Dueño: Santi.
 */
#include "fd_limits.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>

#include "config.h"

/** Decisión 20. Si no se puede leer el límite se asume el soft habitual. */
#define FD_LIMIT_FALLBACK 1024

unsigned
fd_limits_init(void) {
    rlim_t limit = FD_LIMIT_FALLBACK;
    struct rlimit rl;

    if(getrlimit(RLIMIT_NOFILE, &rl) == -1) {
        fprintf(stderr, "getrlimit: %s\n", strerror(errno));
    } else {
        rlim_t target = CONFIG_FD_TARGET;
        if(rl.rlim_max != RLIM_INFINITY && rl.rlim_max < target) {
            target = rl.rlim_max;
        }
        if(rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur < target) {
            const struct rlimit raised = { .rlim_cur = target, .rlim_max = rl.rlim_max };
            if(setrlimit(RLIMIT_NOFILE, &raised) == 0) {
                rl.rlim_cur = target;
            } else {
                fprintf(stderr, "setrlimit: %s\n", strerror(errno));
            }
        }
        // Un límite mayor no se baja, pero el cálculo usa como mucho CONFIG_FD_TARGET.
        limit = rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur < CONFIG_FD_TARGET
              ? rl.rlim_cur : CONFIG_FD_TARGET;
    }

    unsigned clients = limit > CONFIG_FD_RESERVE ? (unsigned)((limit - CONFIG_FD_RESERVE) / 2) : 0;
    if(clients < CONFIG_CLIENTS_REQUIRED) {
        fprintf(stderr, "aviso: el límite de descriptores (%llu) alcanza para %u clientes; "
                "se exigen %u (subir ulimit -n)\n",
                (unsigned long long)limit, clients, CONFIG_CLIENTS_REQUIRED);
    }
    // max_clients en 0 no dejaría entrar a nadie, y SET no lo acepta.
    return clients > 0 ? clients : 1;
}
