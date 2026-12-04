/**
 * conn.c - una conexión del proxy. Dueño: Santi.
 */
#include "conn.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "clock.h"
#include "config.h"
#include "handshake.h"
#include "metrics.h"

/**
 * Reglas y motivos: docs/contratos.md §3 a §6. Los handlers de estado nunca cierran:
 * after_event() es el único camino al cierre.
 */

/** por evento; el resto, en la vuelta siguiente */
#define ACCEPT_BATCH        32
#define SWEEP_INTERVAL_MS   (CONFIG_TICK_MS / 4)
#define LINGER_DISCARD      4096

static fd_selector  selector;
static int          listener = -1;
static bool         accepting;
/** pausa tras un accept() fallido por falta de descriptores o memoria */
static int64_t      accept_paused_until;
static int64_t      next_sweep;

static struct conn *conns;
static unsigned     count;
static uint64_t     last_id;

static void conn_close(struct conn *c);

/* ---- Utilidades -------------------------------------------------------------- */

static bool
would_block(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

static int
set_nonblocking(int fd) {
    // No selector_fd_set_nio: usa F_GETFD (decisiones.md §7).
    const int flags = fcntl(fd, F_GETFL, 0);
    return flags == -1 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static struct conn *
conn_of(struct selector_key *key) {
    return key->data;
}

static unsigned
current_state(struct conn *c) {
    return stm_state(&c->stm);
}

static void
set_interests(struct conn *c, fd_interest client, fd_interest origin) {
    selector_set_interest(selector, c->client_fd, client);
    if(c->origin_fd != -1) {
        selector_set_interest(selector, c->origin_fd, origin);
    }
}

/* ---- Socket pasivo ----------------------------------------------------------- */

/**
 * Decisión 10. Sin pausar, el pedido pendiente en el kernel haría girar el loop sin
 * parar (al máximo de clientes o con EMFILE).
 */
static void
update_accepting(int64_t now) {
    if(listener == -1) {
        return;
    }
    const bool want = count < config_get()->max_clients && now >= accept_paused_until;
    if(want != accepting) {
        if(selector_set_interest(selector, listener, want ? OP_READ : OP_NOOP)
           == SELECTOR_SUCCESS) {
            accepting = want;
        }
    }
}

static const struct fd_handler conn_handler;
static const struct state_machine conn_stm;

/** si falla, quien llama cierra `fd` */
static bool
conn_new(int fd, const struct sockaddr_storage *addr) {
    if(set_nonblocking(fd) == -1) {
        return false;
    }

    // Un SET de buffer_size vale para las conexiones nuevas.
    const size_t size = config_get()->buffer_size;
    struct conn *c = calloc(1, sizeof(*c));
    if(c == NULL) {
        return false;
    }
    c->raw[DIR_C2O] = malloc(size);
    c->raw[DIR_O2C] = malloc(size);
    if(c->raw[DIR_C2O] == NULL || c->raw[DIR_O2C] == NULL) {
        free(c->raw[DIR_C2O]);
        free(c->raw[DIR_O2C]);
        free(c);
        return false;
    }

    const int64_t now = clock_now_ms();
    c->selector    = selector;
    c->client_fd   = fd;
    c->origin_fd   = -1;
    c->opened_at   = now;
    // No se renueva en todo el handshake (contratos.md §4).
    c->deadline    = now + config_get()->handshake_timeout_ms;
    c->id          = ++last_id;
    c->client_addr = *addr;
    for(int d = 0; d < DIR_COUNT; d++) {
        buffer_init(&c->buf[d], size, c->raw[d]);
    }
    connect_ctx_init(&c->connect);
    c->stm = conn_stm;
    stm_init(&c->stm);

    if(selector_register(selector, fd, &conn_handler, OP_READ, c) != SELECTOR_SUCCESS) {
        connect_ctx_destroy(&c->connect);
        free(c->raw[DIR_C2O]);
        free(c->raw[DIR_O2C]);
        free(c);
        return false;
    }
    c->references = 1;

    c->next = conns;
    if(conns != NULL) {
        conns->prev = c;
    }
    conns = c;
    count++;
    metrics_conn_opened();
    return true;
}

static void
passive_accept(struct selector_key *key) {
    for(int i = 0; i < ACCEPT_BATCH && count < config_get()->max_clients; i++) {
        struct sockaddr_storage addr;
        socklen_t len = sizeof(addr);
        const int fd = accept(key->fd, (struct sockaddr *)&addr, &len);
        if(fd == -1) {
            if(errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM) {
                accept_paused_until = clock_now_ms() + CONFIG_TICK_MS;
            }
            break;
        }
        if(!conn_new(fd, &addr)) {
            close(fd);
        }
    }
    update_accepting(clock_now_ms());
}

static const struct fd_handler passive_handler = {
    .handle_read = passive_accept,
};

/* ---- E/S del handshake ------------------------------------------------------- */

static bool
is_handshake_read(unsigned state) {
    return state == CONN_HELLO_READ || state == CONN_AUTH_READ || state == CONN_REQUEST_READ;
}

/** único recv del handshake. Con EAGAIN igual procesa: puede haber bytes sobrantes */
static unsigned
handshake_read(struct conn *c, unsigned (*process)(struct conn *)) {
    const unsigned state = current_state(c);
    buffer *b = &c->buf[DIR_C2O];
    bool full = false;

    if(!c->client_eof) {
        buffer_compact(b);
        size_t space;
        uint8_t *ptr = buffer_write_ptr(b, &space);
        if(space == 0) {
            full = true;
        } else {
            const ssize_t n = recv(c->client_fd, ptr, space, 0);
            if(n > 0) {
                buffer_write_adv(b, n);
            } else if(n == 0) {
                c->client_eof = true;
            } else if(!would_block()) {
                return CONN_ERROR;
            }
        }
    }

    const unsigned next = process(c);
    if(next == state && (c->client_eof || full)) {
        // Mensaje incompleto y no pueden llegar más bytes.
        return CONN_ERROR;
    }
    return next;
}

/** único send del handshake. Llama a `done` con la respuesta enviada entera */
static unsigned
handshake_write(struct conn *c, unsigned (*done)(struct conn *)) {
    buffer *b = &c->buf[DIR_O2C];
    size_t n;
    uint8_t *ptr = buffer_read_ptr(b, &n);

    if(n > 0) {
        const ssize_t sent = send(c->client_fd, ptr, n, MSG_NOSIGNAL);
        if(sent < 0) {
            return would_block() ? current_state(c) : CONN_ERROR;
        }
        buffer_read_adv(b, sent);
        if(buffer_can_read(b)) {
            return current_state(c);
        }
    }
    return done(c);
}

/* ---- Estados ----------------------------------------------------------------- */

/**
 * Cada estado fija sus intereses al llegar (contratos.md §4). Ningún handler queda en
 * NULL: stm aborta ante un evento sin handler, y puede llegar uno viejo.
 */

static unsigned
ignore_event(struct selector_key *key) {
    return current_state(conn_of(key));
}

static unsigned
to_error(struct selector_key *key) {
    (void)key;
    return CONN_ERROR;
}

static unsigned
to_done(struct selector_key *key) {
    (void)key;
    return CONN_DONE;
}

/** CONN_HELLO_READ */
static void
hello_read_arrival(const unsigned state, struct selector_key *key) {
    (void)state;
    struct conn *c = conn_of(key);
    hello_read_init(c);
    set_interests(c, OP_READ, OP_NOOP);
}

static unsigned
hello_read(struct selector_key *key) {
    return handshake_read(conn_of(key), hello_read_process);
}

/** CONN_HELLO_WRITE, CONN_AUTH_WRITE */
static void
client_write_arrival(const unsigned state, struct selector_key *key) {
    (void)state;
    set_interests(conn_of(key), OP_WRITE, OP_NOOP);
}

static unsigned
hello_write(struct selector_key *key) {
    return handshake_write(conn_of(key), hello_write_done);
}

/** CONN_AUTH_READ */
static void
auth_read_arrival(const unsigned state, struct selector_key *key) {
    (void)state;
    struct conn *c = conn_of(key);
    auth_read_init(c);
    set_interests(c, OP_READ, OP_NOOP);
}

static unsigned
auth_read(struct selector_key *key) {
    return handshake_read(conn_of(key), auth_read_process);
}

static unsigned
auth_write(struct selector_key *key) {
    return handshake_write(conn_of(key), auth_write_done);
}

/** CONN_REQUEST_READ */
static void
request_read_arrival(const unsigned state, struct selector_key *key) {
    (void)state;
    struct conn *c = conn_of(key);
    request_read_init(c);
    set_interests(c, OP_READ, OP_NOOP);
}

static unsigned
request_read(struct selector_key *key) {
    return handshake_read(conn_of(key), request_read_process);
}

/** CONN_RESOLVING: no se lee al cliente; si se va, se nota al responder */
static void
resolving_arrival(const unsigned state, struct selector_key *key) {
    (void)state;
    struct conn *c = conn_of(key);
    set_interests(c, OP_NOOP, OP_NOOP);
    conn_set_deadline(c, config_get()->dns_timeout_ms);
}

static unsigned
resolving_block(struct selector_key *key) {
    return resolve_done(conn_of(key));
}

static unsigned
resolving_timeout(struct selector_key *key) {
    return resolve_timeout(conn_of(key));
}

/** CONN_CONNECTING: el interés del origen y el plazo los fijan attach y connect.c */
static void
connecting_arrival(const unsigned state, struct selector_key *key) {
    (void)state;
    selector_set_interest(selector, conn_of(key)->client_fd, OP_NOOP);
}

static unsigned
connecting_write(struct selector_key *key) {
    struct conn *c = conn_of(key);
    if(key->fd != c->origin_fd) {
        return current_state(c);
    }
    return connect_ready(c);
}

static unsigned
connecting_timeout(struct selector_key *key) {
    return connect_timeout(conn_of(key));
}

/** CONN_REPLY_WRITE */
static void
reply_write_arrival(const unsigned state, struct selector_key *key) {
    (void)state;
    struct conn *c = conn_of(key);
    set_interests(c, OP_WRITE, OP_NOOP);
    conn_set_deadline(c, CONFIG_REPLY_TIMEOUT_MS);
}

static unsigned
reply_write(struct selector_key *key) {
    struct conn *c = conn_of(key);
    if(key->fd != c->client_fd) {
        return current_state(c);
    }
    return handshake_write(c, reply_write_done);
}

/** CONN_COPY: los intereses los maneja copy.c */
static void
copy_arrival(const unsigned state, struct selector_key *key) {
    (void)state;
    struct conn *c = conn_of(key);
    conn_set_deadline(c, config_get()->idle_timeout_ms);
    copy_init(c);
}

static unsigned
copy_on_read(struct selector_key *key) {
    return copy_read(conn_of(key), key->fd);
}

static unsigned
copy_on_write(struct selector_key *key) {
    return copy_write(conn_of(key), key->fd);
}

/** CONN_LINGER (decisión 22): cerrar con bytes sin leer mandaría un RST */
static void
linger_arrival(const unsigned state, struct selector_key *key) {
    (void)state;
    struct conn *c = conn_of(key);
    conn_detach_origin(c);
    shutdown(c->client_fd, SHUT_WR);
    set_interests(c, OP_READ, OP_NOOP);
    conn_set_deadline(c, CONFIG_LINGER_TIMEOUT_MS);
}

static unsigned
linger_read(struct selector_key *key) {
    struct conn *c = conn_of(key);
    if(c->client_eof) {
        return CONN_DONE;
    }
    uint8_t discard[LINGER_DISCARD];
    const ssize_t n = recv(c->client_fd, discard, sizeof(discard), 0);
    if(n == 0 || (n < 0 && !would_block())) {
        return CONN_DONE;
    }
    return CONN_LINGER;
}

static const struct state_definition states[] = {
    {
        .state          = CONN_HELLO_READ,
        .on_arrival     = hello_read_arrival,
        .on_read_ready  = hello_read,
        .on_write_ready = ignore_event,
        .on_block_ready = ignore_event,
        .on_timeout     = to_error,
    }, {
        .state          = CONN_HELLO_WRITE,
        .on_arrival     = client_write_arrival,
        .on_read_ready  = ignore_event,
        .on_write_ready = hello_write,
        .on_block_ready = ignore_event,
        .on_timeout     = to_error,
    }, {
        .state          = CONN_AUTH_READ,
        .on_arrival     = auth_read_arrival,
        .on_read_ready  = auth_read,
        .on_write_ready = ignore_event,
        .on_block_ready = ignore_event,
        .on_timeout     = to_error,
    }, {
        .state          = CONN_AUTH_WRITE,
        .on_arrival     = client_write_arrival,
        .on_read_ready  = ignore_event,
        .on_write_ready = auth_write,
        .on_block_ready = ignore_event,
        .on_timeout     = to_error,
    }, {
        .state          = CONN_REQUEST_READ,
        .on_arrival     = request_read_arrival,
        .on_read_ready  = request_read,
        .on_write_ready = ignore_event,
        .on_block_ready = ignore_event,
        .on_timeout     = to_error,
    }, {
        .state          = CONN_RESOLVING,
        .on_arrival     = resolving_arrival,
        .on_read_ready  = ignore_event,
        .on_write_ready = ignore_event,
        .on_block_ready = resolving_block,
        .on_timeout     = resolving_timeout,
    }, {
        .state          = CONN_CONNECTING,
        .on_arrival     = connecting_arrival,
        .on_read_ready  = ignore_event,
        .on_write_ready = connecting_write,
        .on_block_ready = ignore_event,
        .on_timeout     = connecting_timeout,
    }, {
        .state          = CONN_REPLY_WRITE,
        .on_arrival     = reply_write_arrival,
        .on_read_ready  = ignore_event,
        .on_write_ready = reply_write,
        .on_block_ready = ignore_event,
        .on_timeout     = to_error,
    }, {
        .state          = CONN_COPY,
        .on_arrival     = copy_arrival,
        .on_read_ready  = copy_on_read,
        .on_write_ready = copy_on_write,
        .on_block_ready = ignore_event,
        .on_timeout     = to_error,
    }, {
        .state          = CONN_LINGER,
        .on_arrival     = linger_arrival,
        .on_read_ready  = linger_read,
        .on_write_ready = ignore_event,
        .on_block_ready = ignore_event,
        .on_timeout     = to_done,
    }, {
        .state          = CONN_DONE,
        .on_read_ready  = ignore_event,
        .on_write_ready = ignore_event,
        .on_block_ready = ignore_event,
        .on_timeout     = ignore_event,
    }, {
        .state          = CONN_ERROR,
        .on_read_ready  = ignore_event,
        .on_write_ready = ignore_event,
        .on_block_ready = ignore_event,
        .on_timeout     = ignore_event,
    },
};

_Static_assert(sizeof(states) / sizeof(states[0]) == CONN_ERROR + 1,
               "falta la definición de algún estado");

static const struct state_machine conn_stm = {
    .initial   = CONN_HELLO_READ,
    .states    = states,
    .max_state = CONN_ERROR,
};

/* ---- Despacho de eventos ----------------------------------------------------- */

/**
 * Bytes sobrantes (contratos.md §4): no generan otro evento, así que se procesan acá.
 * Cierra si el estado es terminal: `c` puede quedar liberada.
 */
static void
after_event(struct conn *c, unsigned before) {
    unsigned prev  = before;
    unsigned state = current_state(c);

    while(state != prev && is_handshake_read(state) && buffer_can_read(&c->buf[DIR_C2O])) {
        struct selector_key key = { .s = selector, .fd = c->client_fd, .data = c };
        prev  = state;
        state = stm_handler_read(&c->stm, &key);
    }
    if(state == CONN_DONE || state == CONN_ERROR) {
        conn_close(c);
    }
}

static void
conn_read(struct selector_key *key) {
    struct conn *c = conn_of(key);
    if(c->closing) {
        return;
    }
    const unsigned before = current_state(c);
    stm_handler_read(&c->stm, key);
    after_event(c, before);
}

static void
conn_write(struct selector_key *key) {
    struct conn *c = conn_of(key);
    if(c->closing) {
        return;
    }
    const unsigned before = current_state(c);
    stm_handler_write(&c->stm, key);
    after_event(c, before);
}

static void
conn_free(struct conn *c) {
    if(c->prev != NULL) {
        c->prev->next = c->next;
    } else {
        conns = c->next;
    }
    if(c->next != NULL) {
        c->next->prev = c->prev;
    }
    count--;

    connect_ctx_destroy(&c->connect);
    dissector_destroy(c->dissector);
    free(c->raw[DIR_C2O]);
    free(c->raw[DIR_O2C]);
    free(c);

    metrics_conn_closed();
    update_accepting(clock_now_ms());
}

static void
conn_on_close(struct selector_key *key) {
    struct conn *c = conn_of(key);
    close(key->fd);
    if(key->fd == c->origin_fd) {
        c->origin_fd = -1;
    }
    if(--c->references == 0) {
        conn_free(c);
    }
}

/** libera la conexión. No usar `c` después */
static void
release_client(struct conn *c) {
    selector_unregister_fd(selector, c->client_fd);
}

/** aviso del resolver (contratos.md §5). Si ya no se espera, se descarta */
static void
conn_block(struct selector_key *key) {
    struct conn *c = conn_of(key);

    if(c->closing || current_state(c) != CONN_RESOLVING) {
        if(c->dns_job != NULL) {
            struct addrinfo *result = NULL;
            resolver_take(&c->dns_job, &result);
            if(result != NULL) {
                freeaddrinfo(result);
            }
        }
        if(c->closing) {
            release_client(c);
        }
        return;
    }

    const unsigned before = current_state(c);
    stm_handler_block(&c->stm, key);
    after_event(c, before);
}

static const struct fd_handler conn_handler = {
    .handle_read  = conn_read,
    .handle_write = conn_write,
    .handle_block = conn_block,
    .handle_close = conn_on_close,
};

/* ---- Cierre ------------------------------------------------------------------ */

/**
 * Única función de cierre (contratos.md §5). Con un DNS en vuelo retiene el fd del
 * cliente: el aviso viaja por número de fd. No usar `c` después.
 */
static void
conn_close(struct conn *c) {
    if(c->closing) {
        return;
    }
    if(c->connected) {
        struct access_info info;
        conn_access_info(c, &info);
        access_log_write(ACCESS_CLOSE, &info);
        c->connected = false;
    }
    if(c->tunnel) {
        metrics_tunnel_closed();
        c->tunnel = false;
    }
    conn_detach_origin(c);

    if(c->dns_job != NULL && !resolver_cancel(&c->dns_job)) {
        c->closing = true;
        shutdown(c->client_fd, SHUT_RDWR);
        selector_set_interest(selector, c->client_fd, OP_NOOP);
        return;
    }
    release_client(c);
}

/* ---- API para main.c --------------------------------------------------------- */

bool
conn_init(fd_selector s, int listener_fd) {
    if(selector_register(s, listener_fd, &passive_handler, OP_READ, NULL) != SELECTOR_SUCCESS) {
        return false;
    }
    selector            = s;
    listener            = listener_fd;
    accepting           = true;
    accept_paused_until = 0;
    next_sweep          = 0;
    return true;
}

void
conn_stop_accepting(void) {
    if(listener != -1) {
        // Sin handle_close: el socket lo cierra main.c.
        selector_unregister_fd(selector, listener);
        listener  = -1;
        accepting = false;
    }
}

void
conn_tick(int64_t now_ms) {
    // SET de max_clients o fin de la pausa por EMFILE.
    update_accepting(now_ms);

    if(now_ms < next_sweep) {
        return;
    }
    next_sweep = now_ms + SWEEP_INTERVAL_MS;

    struct conn *next;
    for(struct conn *c = conns; c != NULL; c = next) {
        next = c->next;     // el plazo puede liberar a `c`
        if(c->closing || c->deadline == 0 || now_ms < c->deadline) {
            continue;
        }
        struct selector_key key = { .s = selector, .fd = c->client_fd, .data = c };
        const unsigned before = current_state(c);
        stm_handler_timeout(&c->stm, &key);
        after_event(c, before);
    }
}

unsigned
conn_count(void) {
    return count;
}

void
conn_destroy_all(void) {
    while(conns != NULL) {
        struct conn *c = conns;
        c->dns_job = NULL;  // resolver_destroy() ya los invalidó
        if(c->closing) {
            release_client(c);
        } else {
            conn_close(c);
        }
    }
}

/* ---- API para Tony ----------------------------------------------------------- */

bool
conn_attach_origin(struct conn *c, int fd) {
    if(c->origin_fd != -1
       || selector_register(selector, fd, &conn_handler, OP_WRITE, c) != SELECTOR_SUCCESS) {
        close(fd);
        return false;
    }
    c->origin_fd = fd;
    c->references++;
    return true;
}

void
conn_detach_origin(struct conn *c) {
    if(c->origin_fd != -1) {
        selector_unregister_fd(selector, c->origin_fd);     // conn_on_close lo cierra
    }
}

void
conn_set_deadline(struct conn *c, int64_t ms) {
    c->deadline = clock_now_ms() + ms;
}

void
conn_access_info(const struct conn *c, struct access_info *out) {
    const bool fqdn = c->has_request && c->request.atyp == SOCKS_ATYP_FQDN;
    *out = (struct access_info) {
        .conn_id     = c->id,
        .user        = c->username[0] != '\0' ? c->username : NULL,
        .client      = (const struct sockaddr *)&c->client_addr,
        .fqdn        = fqdn ? c->request.addr.fqdn : NULL,
        .dst_port    = c->has_request ? c->request.port : 0,
        .origin      = c->origin_addr.ss_family != 0
                           ? (const struct sockaddr *)&c->origin_addr : NULL,
        .reply       = c->reply,
        .bytes_c2o   = c->bytes[DIR_C2O],
        .bytes_o2c   = c->bytes[DIR_O2C],
        .duration_ms = clock_now_ms() - c->opened_at,
    };
}
