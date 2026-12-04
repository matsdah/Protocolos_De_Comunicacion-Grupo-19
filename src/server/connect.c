/**
 * connect.c - conexión al origen con reintentos. Dueño: Tony.
 */
#include "connect.h"

#include <errno.h>
#include <netinet/in.h>
#include <string.h>
#include <unistd.h>

#include "clock.h"
#include "config.h"
#include "conn.h"
#include "handshake.h"
#include "policy.h"
#include "reply.h"
#include "selector.h"

/**
 * Conexión al origen (decisión 13): las candidatas se prueban en orden, de a una, con un
 * plazo por intento y uno para todos. Si ninguna conecta se responde el error del último
 * intento (decisión 14).
 *
 * Los descriptores los maneja conn.c: acá se crean y se le entregan con
 * conn_attach_origin(). Solo se cierran acá si connect() falla antes de entregarlos.
 *
 * Los plazos se leen de config al empezar cada intento: un SET vale desde el siguiente.
 * El total se fija con el primer intento de la conexión.
 */

void
connect_ctx_init(struct connect_ctx *ctx) {
    *ctx = (struct connect_ctx) { .last_error = SOCKS_REPLY_GENERAL_FAILURE };
}

void
connect_ctx_destroy(struct connect_ctx *ctx) {
    if(ctx->resolved != NULL) {
        freeaddrinfo(ctx->resolved);
        ctx->resolved = NULL;
    }
    ctx->next = NULL;
}

void
connect_ctx_set_literal(struct connect_ctx *ctx, const struct sockaddr *sa, socklen_t len) {
    // Una longitud imposible sería un error de programación: sin candidatas, connect_start
    // responde last_error (0x01).
    if(sa == NULL || len == 0 || len > sizeof(ctx->literal_addr)) {
        ctx->next = NULL;
        return;
    }
    memset(&ctx->literal_addr, 0, sizeof(ctx->literal_addr));
    memcpy(&ctx->literal_addr, sa, len);
    ctx->literal = (struct addrinfo) {
        .ai_family   = sa->sa_family,
        .ai_socktype = SOCK_STREAM,
        .ai_protocol = IPPROTO_TCP,
        .ai_addrlen  = len,
        .ai_addr     = (struct sockaddr *)&ctx->literal_addr,
    };
    ctx->next = &ctx->literal;
}

void
connect_ctx_set_resolved(struct connect_ctx *ctx, struct addrinfo *list) {
    ctx->resolved = list;
    ctx->next     = list;
}

/** columna 7 de access.log: la última IP que se consideró, aunque la política la rechace */
static void
remember_origin(struct conn *c, const struct addrinfo *ai) {
    const size_t len = ai->ai_addrlen < sizeof(c->origin_addr) ? ai->ai_addrlen
                                                               : sizeof(c->origin_addr);
    memset(&c->origin_addr, 0, sizeof(c->origin_addr));
    memcpy(&c->origin_addr, ai->ai_addr, len);
}

/**
 * Inicia un intento contra `ai`, que empieza en `now`. Retorna false si no se pudo iniciar;
 * el motivo queda en last_error.
 */
static bool
start_attempt(struct conn *c, const struct addrinfo *ai, int64_t now) {
    struct connect_ctx *ctx = &c->connect;
    remember_origin(c, ai);

    if(ai->ai_family != AF_INET && ai->ai_family != AF_INET6) {
        ctx->last_error = SOCKS_REPLY_ATYP_NOT_SUPPORTED;
        return false;
    }
    // Para cada candidata, no para el nombre: un FQDN puede resolver a loopback (policy.h).
    if(!policy_allows(ai->ai_addr)) {
        ctx->last_error = SOCKS_REPLY_NOT_ALLOWED;
        return false;
    }

    const int fd = socket(ai->ai_family, SOCK_STREAM, IPPROTO_TCP);
    if(fd == -1) {
        ctx->last_error = reply_from_errno(errno);   // EMFILE, ENFILE...: 0x01
        return false;
    }
    // Un connect() no bloqueante interrumpido sigue en curso (POSIX), como EINPROGRESS.
    if(selector_fd_set_nio(fd) == -1
       || (connect(fd, ai->ai_addr, ai->ai_addrlen) == -1
           && errno != EINPROGRESS && errno != EINTR)) {
        ctx->last_error = reply_from_errno(errno);
        close(fd);
        return false;
    }
    // Aunque connect() haya terminado en el acto, se espera el evento (connect.h).
    if(!conn_attach_origin(c, fd)) {                // si falla, conn.c cierra el fd
        ctx->last_error = SOCKS_REPLY_GENERAL_FAILURE;
        return false;
    }
    // Vencimiento absoluto: el menor entre el del intento y el total (contratos.md §4).
    // conn_set_deadline toma ms desde ahora: se le pasa lo que falta según una muestra
    // nueva del reloj, para no correr el vencimiento por lo que tardaron socket y connect.
    const int64_t attempt = now + config_get()->connect_attempt_timeout_ms;
    ctx->attempt_deadline = attempt < ctx->total_deadline ? attempt : ctx->total_deadline;
    conn_set_deadline(c, ctx->attempt_deadline - clock_now_ms());
    return true;
}

unsigned
connect_start(struct conn *c) {
    struct connect_ctx *ctx = &c->connect;
    ctx->attempt_deadline = 0;
    if(ctx->total_deadline == 0) {
        ctx->total_deadline = clock_now_ms() + config_get()->connect_total_timeout_ms;
    }
    while(ctx->next != NULL) {
        // Una muestra por candidata: probar las anteriores también consume tiempo.
        const int64_t now = clock_now_ms();
        if(now >= ctx->total_deadline) {
            break;      // venció el total: se responde el error del último intento
        }
        const struct addrinfo *ai = ctx->next;
        ctx->next = ai->ai_next;
        if(start_attempt(c, ai, now)) {
            return CONN_CONNECTING;
        }
    }
    return handshake_fail(c, ctx->last_error);
}

/** el intento en curso falló: se descarta su socket y se prueba la siguiente */
static unsigned
attempt_failed(struct conn *c, enum socks_reply code) {
    c->connect.last_error = code;
    conn_detach_origin(c);
    return connect_start(c);
}

unsigned
connect_ready(struct conn *c) {
    // Un aviso que llega con el intento vencido no cuenta, aunque haya conectado: el plazo
    // es el de la decisión 13, no el del barrido.
    if(c->connect.attempt_deadline != 0 && clock_now_ms() >= c->connect.attempt_deadline) {
        return attempt_failed(c, SOCKS_REPLY_TTL_EXPIRED);
    }
    int err = 0;
    socklen_t len = sizeof(err);
    if(getsockopt(c->origin_fd, SOL_SOCKET, SO_ERROR, &err, &len) == -1) {
        err = errno;
    }
    if(err == 0) {
        // SO_ERROR en 0 no alcanza: un connect() en curso también lo informa (connect.h).
        struct sockaddr_storage peer;
        len = sizeof(peer);
        if(getpeername(c->origin_fd, (struct sockaddr *)&peer, &len) == 0) {
            return handshake_succeed(c);
        }
        if(errno == ENOTCONN) {
            return CONN_CONNECTING;
        }
        err = errno;
    }
    return attempt_failed(c, reply_from_errno(err));
}

unsigned
connect_timeout(struct conn *c) {
    return attempt_failed(c, SOCKS_REPLY_TTL_EXPIRED);
}
