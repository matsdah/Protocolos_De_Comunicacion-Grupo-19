#ifndef ACCESS_LOG_H
#define ACCESS_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

#include "socks5.h"

/**
 * access_log.h - registro de acceso (decisión 17). Dueño: Mats.
 *
 * Lo usan handshake.c (Tony), conn.c y main.c (Santi).
 *
 * Solo se usa desde el hilo principal. Escribir un registro nunca falla para quien
 * llama: si el disco falla se cuenta con metrics_log_lost().
 *
 * El formato está en docs/contratos.md, "Formato de access.log".
 */

enum access_event {
    /** credenciales inválidas */
    ACCESS_AUTH_FAIL,
    /** el pedido se rechazó o no se pudo conectar */
    ACCESS_REJECT,
    /** se conectó con el origen */
    ACCESS_CONNECT,
    /** se cerró una conexión que tuvo ACCESS_CONNECT. Siempre hay uno por cada uno */
    ACCESS_CLOSE,
};

/**
 * Datos de un acceso. Los punteros son válidos solo durante la llamada.
 *
 * `user` y `fqdn` pueden venir de un cliente sin autenticar: hay que escaparlos. Sin
 * eso, un salto de línea permitiría inventar líneas en el registro.
 */
struct access_info {
    /** identifica la conexión: une ACCESS_CONNECT con ACCESS_CLOSE */
    uint64_t               conn_id;
    /** NULL si es anónimo. En ACCESS_AUTH_FAIL, el nombre que intentó */
    const char            *user;
    /**
     * Largo de `user` cuando puede tener bytes cero (el nombre de ACCESS_AUTH_FAIL, R-29).
     * En 0, `user` es una cadena terminada en cero.
     */
    size_t                 user_len;
    const struct sockaddr *client;
    /** NULL si pidió una IP o todavía no hubo pedido */
    const char            *fqdn;
    /** 0 si todavía no hubo pedido */
    uint16_t               dst_port;
    /** última IP de destino que se intentó. NULL si no se llegó a ninguna */
    const struct sockaddr *origin;
    enum socks_reply       reply;
    /** solo con ACCESS_CLOSE */
    uint64_t               bytes_c2o;
    uint64_t               bytes_o2c;
    int64_t                duration_ms;
};

/** abre el archivo en modo agregar. Retorna false si no se puede */
bool access_log_init(const char *path);
/** vuelca lo pendiente y cierra */
void access_log_destroy(void);

/** agrega una línea al buffer en memoria */
void access_log_write(enum access_event event, const struct access_info *info);

/** vuelca el buffer al archivo. main.c la llama una vez por vuelta */
void access_log_flush(void);

#endif
