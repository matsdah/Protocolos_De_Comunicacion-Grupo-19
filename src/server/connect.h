#ifndef CONNECT_H
#define CONNECT_H

#include <netdb.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/socket.h>

#include "socks5.h"

/**
 * connect.h - conexión al origen con reintentos (decisión 13). Dueño: Tony.
 *
 * No maneja descriptores por su cuenta: los entrega a conn.c con
 * conn_attach_origin() y los descarta con conn_detach_origin().
 *
 * Las funciones que reciben la conexión retornan el estado siguiente
 * (enum conn_state).
 */
struct conn;

/** datos del intento en curso. Vive dentro de struct conn */
struct connect_ctx {
    /** lista de getaddrinfo, o NULL si el cliente pidió una IP */
    struct addrinfo        *resolved;
    /** próxima candidata */
    const struct addrinfo  *next;
    /** candidata única cuando el cliente pidió una IP */
    struct addrinfo         literal;
    struct sockaddr_storage literal_addr;
    /** vencimiento de todos los intentos (clock_now_ms), 0 si no empezó */
    int64_t                 total_deadline;
    /**
     * vencimiento del intento en curso (clock_now_ms), 0 si no hay. connect_ready lo
     * verifica: el barrido de plazos de conn.c corre después de atender los eventos, así
     * que el aviso de escritura puede llegar con el intento ya vencido
     */
    int64_t                 attempt_deadline;
    /** qué responder si no quedan candidatas: el error del último intento */
    enum socks_reply        last_error;
};

void connect_ctx_init(struct connect_ctx *ctx);
/** libera la lista. Puede llamarse más de una vez */
void connect_ctx_destroy(struct connect_ctx *ctx);

/** candidata única a partir de una IP pedida por el cliente */
void connect_ctx_set_literal(struct connect_ctx *ctx, const struct sockaddr *sa, socklen_t len);
/** candidatas de getaddrinfo. Toma posesión de la lista */
void connect_ctx_set_resolved(struct connect_ctx *ctx, struct addrinfo *list);

/**
 * Prueba la próxima candidata permitida por policy.h. Si ninguna se puede iniciar
 * responde `last_error`.
 *
 * Retorna CONN_CONNECTING o CONN_REPLY_WRITE. No espera: aunque connect() termine
 * en el acto se pasa por CONN_CONNECTING, para tener un solo camino.
 */
unsigned connect_start(struct conn *c);

/**
 * El socket del origen está listo para escritura. Retorna CONN_REPLY_WRITE si
 * conectó, o lo que retorne connect_start() si falló y hay que probar otra.
 *
 * SO_ERROR en 0 NO alcanza para dar por hecha la conexión: puede llegar un evento
 * viejo de otro socket con el mismo número de fd, y un connect() en curso también
 * informa 0. Hay que confirmar con getpeername(); si da ENOTCONN, sigue en
 * CONN_CONNECTING.
 */
unsigned connect_ready(struct conn *c);

/** venció el plazo del intento: descarta el socket y prueba la siguiente */
unsigned connect_timeout(struct conn *c);

#endif
