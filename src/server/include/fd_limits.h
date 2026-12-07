#ifndef FD_LIMITS_H
#define FD_LIMITS_H

/**
 * fd_limits.h - límite de descriptores y de clientes (decisión 20). Dueño: Santi.
 *
 * No se llama limits.h porque taparía al <limits.h> del sistema.
 */

/**
 * Lleva RLIMIT_NOFILE hasta CONFIG_FD_TARGET, o hasta el máximo permitido, y
 * retorna cuántos clientes entran: (límite - CONFIG_FD_RESERVE) / 2. Si son menos
 * de CONFIG_CLIENTS_REQUIRED avisa por stderr.
 */
unsigned fd_limits_init(void);

#endif
