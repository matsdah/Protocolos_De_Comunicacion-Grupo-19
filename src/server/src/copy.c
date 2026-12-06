/**
 * copy.c - copia bidireccional del túnel. Dueño: Santi.
 */
#include "copy.h"

#include <errno.h>
#include <sys/socket.h>

#include "config.h"
#include "conn.h"
#include "metrics.h"

/**
 * Intereses según los buffers (copy.h). Cada send ocurre solo en su evento de
 * escritura, aunque eso cueste una vuelta más del selector.
 */

static bool
would_block(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

static int
receiver_fd(const struct conn *c, enum direction dir) {
    return dir == DIR_C2O ? c->origin_fd : c->client_fd;
}

/** cuenta el lugar que se recupera al compactar, a diferencia de buffer_can_write */
static bool
has_space(const buffer *b) {
    return (b->write - b->read) < (b->limit - b->data);
}

/** cierre parcial: con EOF del emisor y su buffer vacío, shutdown del receptor */
static void
propagate_eof(struct conn *c, enum direction dir) {
    struct copy_ctx *ctx = &c->copy;
    if(ctx->eof[dir] && !ctx->shut[dir] && !buffer_can_read(&c->buf[dir])) {
        shutdown(receiver_fd(c, dir), SHUT_WR);     // si el receptor ya se fue, da igual
        ctx->shut[dir] = true;
    }
}

/** fija los intereses de los dos sockets y retorna el estado siguiente */
static unsigned
update(struct conn *c) {
    struct copy_ctx *ctx = &c->copy;
    if(ctx->shut[DIR_C2O] && ctx->shut[DIR_O2C]) {
        return CONN_DONE;
    }

    // Índice 0: cliente, 1: origen. El emisor del sentido `d` es el índice `d`.
    fd_interest interest[DIR_COUNT] = { OP_NOOP, OP_NOOP };
    for(int d = 0; d < DIR_COUNT; d++) {
        const enum direction dir = (enum direction)d;
        if(!ctx->eof[dir] && has_space(&c->buf[dir])) {
            interest[d] |= OP_READ;
        }
        if(buffer_can_read(&c->buf[dir])) {
            interest[1 - d] |= OP_WRITE;
        }
    }
    selector_set_interest(c->selector, c->client_fd, interest[0]);
    selector_set_interest(c->selector, c->origin_fd, interest[1]);
    return CONN_COPY;
}

void
copy_init(struct conn *c) {
    c->copy = (struct copy_ctx) { 0 };
    c->copy.eof[DIR_C2O] = c->client_eof;
    c->tunnel = true;
    metrics_tunnel_opened();

    if(c->dissector == NULL) {
        struct access_info info;
        conn_access_info(c, &info);
        c->dissector = dissector_new(&info);
    }
    // Los bytes sobrantes del handshake también son del túnel.
    size_t n;
    const uint8_t *pending = buffer_read_ptr(&c->buf[DIR_C2O], &n);
    if(n > 0) {
        dissector_feed(c->dissector, DIR_C2O, pending, n);
    }

    propagate_eof(c, DIR_C2O);
    update(c);
}

unsigned
copy_read(struct conn *c, int fd) {
    enum direction dir;
    if(fd == c->client_fd) {
        dir = DIR_C2O;
    } else if(fd == c->origin_fd) {
        dir = DIR_O2C;
    } else {
        return CONN_COPY;
    }
    buffer *b = &c->buf[dir];
    if(c->copy.eof[dir] || !has_space(b)) {
        // Evento viejo: el interés ya no era de lectura.
        return update(c);
    }

    buffer_compact(b);
    size_t space;
    uint8_t *ptr = buffer_write_ptr(b, &space);
    const ssize_t n = recv(fd, ptr, space, 0);
    if(n > 0) {
        dissector_feed(c->dissector, dir, ptr, (size_t)n);
        buffer_write_adv(b, n);
        conn_set_deadline(c, config_get()->idle_timeout_ms);
    } else if(n == 0) {
        c->copy.eof[dir] = true;
        propagate_eof(c, dir);
    } else if(!would_block()) {
        return CONN_ERROR;
    }
    return update(c);
}

unsigned
copy_write(struct conn *c, int fd) {
    enum direction dir;
    if(fd == c->origin_fd) {
        dir = DIR_C2O;
    } else if(fd == c->client_fd) {
        dir = DIR_O2C;
    } else {
        return CONN_COPY;
    }
    buffer *b = &c->buf[dir];

    size_t n;
    uint8_t *ptr = buffer_read_ptr(b, &n);
    if(n > 0) {
        const ssize_t sent = send(fd, ptr, n, MSG_NOSIGNAL);
        if(sent > 0) {
            buffer_read_adv(b, sent);
            c->bytes[dir] += (uint64_t)sent;
            metrics_bytes(dir, (uint64_t)sent);
            conn_set_deadline(c, config_get()->idle_timeout_ms);
        } else if(sent < 0 && !would_block()) {
            return CONN_ERROR;
        }
    }
    propagate_eof(c, dir);
    return update(c);
}
