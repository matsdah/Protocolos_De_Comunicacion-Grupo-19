#ifndef CONN_H
#define CONN_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/socket.h>

#include "access_log.h"
#include "auth.h"
#include "buffer.h"
#include "connect.h"
#include "copy.h"
#include "direction.h"
#include "dissector.h"
#include "hello.h"
#include "request.h"
#include "resolver.h"
#include "selector.h"
#include "stm.h"

/**
 * conn.h - una conexión del proxy. Dueño: Santi. Lo usa Tony.
 *
 * conn.c es el único que:
 *   - registra y cierra los descriptores de la conexión;
 *   - lee y escribe sockets durante el handshake;
 *   - cambia intereses en el selector (salvo copy.c en CONN_COPY);
 *   - crea y libera struct conn.
 *
 * El detalle y los motivos están en docs/contratos.md.
 */

/**
 * Estados. El orden importa: stm exige que sean correlativos desde 0.
 *
 * on_arrival no puede fallar ni elegir otro estado (stm no lo permite): lo que pueda
 * fallar se hace en la función que retorna el estado.
 */
enum conn_state {
    CONN_HELLO_READ,
    CONN_HELLO_WRITE,
    CONN_AUTH_READ,
    CONN_AUTH_WRITE,
    CONN_REQUEST_READ,
    CONN_RESOLVING,
    CONN_CONNECTING,
    CONN_REPLY_WRITE,
    CONN_COPY,
    /**
     * Ya se envió el último mensaje: se cerró la escritura y se descarta lo que
     * llegue hasta el EOF o el plazo. Cerrar con bytes sin leer manda un RST, que
     * puede hacer que el cliente pierda la respuesta de error.
     */
    CONN_LINGER,
    /* terminales */
    CONN_DONE,
    CONN_ERROR,
};

struct conn {
    /* ---- Uso interno de conn.c: los demás no lo tocan ------------------------- */

    struct conn          *prev, *next;
    fd_selector           selector;
    /** -1 si no está abierto. client_fd no cambia mientras exista la conexión */
    int                   client_fd;
    int                   origin_fd;
    /** descriptores registrados en el selector. Con 0 se libera */
    unsigned              references;
    /** se pidió cerrar pero hay un job de DNS en vuelo */
    bool                  closing;
    /** vencimiento del estado actual (clock_now_ms) */
    int64_t               deadline;
    int64_t               opened_at;
    struct state_machine  stm;
    uint8_t              *raw[DIR_COUNT];

    /* ---- Se fijan al aceptar: solo lectura ------------------------------------ */

    /** único en la vida del proceso */
    uint64_t                id;
    struct sockaddr_storage client_addr;

    /* ---- Compartido ----------------------------------------------------------- */

    /**
     * Un buffer por sentido. Durante el handshake DIR_C2O recibe los mensajes del
     * cliente y DIR_O2C lleva las respuestas. Al pasar a CONN_COPY son los mismos:
     * lo que sobró del handshake ya está donde tiene que estar.
     */
    buffer                buf[DIR_COUNT];
    /** el cliente cerró su escritura. Lo escribe conn.c */
    bool                  client_eof;

    /* ---- Handshake: los escribe Tony ------------------------------------------ */

    /** parser del mensaje actual. Solo vale durante su estado */
    union {
        struct hello_parser   hello;
        struct auth_parser    auth;
        struct request_parser request;
    } parser;

    enum socks_method     method;
    bool                  authenticated;
    /** copia del nombre. Con ACCESS_AUTH_FAIL, el que se intentó. Vacío si es anónimo */
    char                  username[SOCKS_STR_MAX + 1];

    /** hubo un pedido válido en `request` */
    bool                  has_request;
    struct socks_request  request;
    /** última respuesta armada. Solo tiene sentido si hubo un pedido */
    enum socks_reply      reply;
    /**
     * Se conectó con el origen y se registró ACCESS_CONNECT: al cerrar corresponde
     * ACCESS_CLOSE. No es lo mismo que `tunnel`: el cliente pudo irse antes.
     */
    bool                  connected;

    /** job en curso o NULL. conn.c lo consulta al cerrar */
    struct resolver_job  *dns_job;
    struct connect_ctx    connect;
    /** última IP que se intentó. ss_family en 0 si ninguna */
    struct sockaddr_storage origin_addr;

    /* ---- Túnel: los escribe copy.c -------------------------------------------- */

    struct copy_ctx       copy;
    /** hubo túnel: al cerrar hay que contarlo */
    bool                  tunnel;
    uint64_t              bytes[DIR_COUNT];
    /** NULL si no corresponde */
    struct dissector     *dissector;
};

/* ---- Para main.c ---------------------------------------------------------------- */

/** registra el socket pasivo, que sigue siendo de quien llama */
bool conn_init(fd_selector s, int listener_fd);
/**
 * Deja de aceptar: saca el socket pasivo del selector, que sigue siendo de quien llama (main lo
 * cierra). Se puede llamar más de una vez
 */
void conn_stop_accepting(void);
/** atiende plazos vencidos. Una vez por vuelta */
void conn_tick(int64_t now_ms);
unsigned conn_count(void);
/**
 * Cierra todas. Llamar después de resolver_destroy() (ya no llegan avisos) y antes
 * de selector_destroy().
 */
void conn_destroy_all(void);

/* ---- Para Tony (connect.c y handshake.c) ----------------------------------------- */

/**
 * Entrega a la conexión un socket no bloqueante con connect() en curso. Lo registra
 * con interés de escritura y desde ahí es de conn.c. Si falla lo cierra y retorna
 * false. Precondición: no hay otro (origin_fd == -1).
 */
bool conn_attach_origin(struct conn *c, int fd);

/** desregistra y cierra el socket del origen. No libera la conexión */
void conn_detach_origin(struct conn *c);

/** cambia el vencimiento del estado actual, en ms desde ahora */
void conn_set_deadline(struct conn *c, int64_t ms);

/** llena los datos para el registro. Los punteros apuntan dentro de `c` */
void conn_access_info(const struct conn *c, struct access_info *out);

#endif
