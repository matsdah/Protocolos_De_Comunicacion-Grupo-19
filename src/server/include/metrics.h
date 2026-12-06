#ifndef METRICS_H
#define METRICS_H

#include <stdint.h>

#include "direction.h"
#include "socks5.h"

/**
 * metrics.h - contadores (decisión 16). Dueño: Mats.
 *
 * Los actualizan conn.c y copy.c (Santi), handshake.c (Tony) y log_buffer.c (Mats).
 *
 * Solo se usan desde el hilo principal: los hilos del resolver no pueden llamarlos.
 *
 * Cada función tiene UN solo lugar de llamada (ver docs/contratos.md, "Métricas y
 * registro"). Llamarla desde otro lado cuenta dos veces.
 */

/** conn.c: se aceptó y se creó una conexión */
void metrics_conn_opened(void);
/** conn.c: se liberó la conexión */
void metrics_conn_closed(void);

/** copy.c: comenzó un túnel */
void metrics_tunnel_opened(void);
/** conn.c: se cerró una conexión que tenía túnel */
void metrics_tunnel_closed(void);

/** copy.c: send() aceptó `n` bytes. No incluye el handshake */
void metrics_bytes(enum direction dir, uint64_t n);

/** handshake.c: credenciales inválidas */
void metrics_auth_failed(void);
/** handshake.c: se armó una respuesta, incluida la exitosa */
void metrics_reply(enum socks_reply code);

/** log_buffer.c: líneas de access.log o credentials.log que no se pudieron escribir */
void metrics_log_lost(uint64_t lines);

/**
 * Copia de los contadores. Las métricas nuevas se agregan acá: quien las muestra
 * recibe el struct entero y no cambia de firma.
 */
struct metrics_snapshot {
    uint64_t conns_total;
    uint64_t conns_current;
    uint64_t conns_peak;
    uint64_t tunnels_total;
    uint64_t tunnels_current;
    /** índice: enum direction */
    uint64_t bytes[DIR_COUNT];
    uint64_t auth_failed;
    /** índice: enum socks_reply */
    uint64_t replies[SOCKS_REPLY_COUNT];
    uint64_t log_lost;
    /** desde metrics_init() */
    uint64_t uptime_ms;
};

void metrics_init(void);
void metrics_get(struct metrics_snapshot *out);

#endif
