/**
 * conn_test.c - pruebas de conn.c y copy.c con sockets reales. Dueño: Santi.
 *
 * Define acá handshake.h y connect.h de juguete (contratos.md §11), así el enlazador
 * no toma los de libserver.a. Protocolo de a un byte:
 *   'H' -> 'h'                saludo
 *   'R' | 'X' | 'F' -> 'K' | 'F'
 *       'R': origen de eco, 'X': puerto cerrado, 'F': rechazo (pasa por CONN_LINGER)
 *
 * Este hilo corre el selector; clientes y eco, en otros hilos con sockets bloqueantes.
 */
#include <arpa/inet.h>
#include <check.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "clock.h"
#include "config.h"
#include "conn.h"
#include "connect.h"
#include "handshake.h"
#include "selector.h"

/* ---- Handshake de juguete ------------------------------------------------------ */

static struct sockaddr_in echo_addr;
static struct sockaddr_in closed_addr;

static bool
take_byte(struct conn *c, uint8_t *out) {
    if(!buffer_can_read(&c->buf[DIR_C2O])) {
        return false;
    }
    *out = buffer_read(&c->buf[DIR_C2O]);
    return true;
}

static unsigned
respond(struct conn *c, uint8_t byte, unsigned next) {
    buffer_write(&c->buf[DIR_O2C], byte);
    return next;
}

void hello_read_init(struct conn *c) { (void)c; }

unsigned
hello_read_process(struct conn *c) {
    uint8_t b;
    if(!take_byte(c, &b)) {
        return CONN_HELLO_READ;
    }
    return b == 'H' ? respond(c, 'h', CONN_HELLO_WRITE) : CONN_ERROR;
}

unsigned hello_write_done(struct conn *c) { (void)c; return CONN_REQUEST_READ; }

void     auth_read_init(struct conn *c)    { (void)c; }
unsigned auth_read_process(struct conn *c) { (void)c; return CONN_ERROR; }
unsigned auth_write_done(struct conn *c)   { (void)c; return CONN_ERROR; }

void request_read_init(struct conn *c) { (void)c; }

unsigned
request_read_process(struct conn *c) {
    uint8_t b;
    if(!take_byte(c, &b)) {
        return CONN_REQUEST_READ;
    }
    c->has_request = true;
    switch(b) {
        case 'R':
            connect_ctx_set_literal(&c->connect, (struct sockaddr *)&echo_addr,
                                    sizeof(echo_addr));
            return connect_start(c);
        case 'X':
            connect_ctx_set_literal(&c->connect, (struct sockaddr *)&closed_addr,
                                    sizeof(closed_addr));
            return connect_start(c);
        case 'F':
            return handshake_fail(c, SOCKS_REPLY_NOT_ALLOWED);
        default:
            return CONN_ERROR;
    }
}

unsigned resolve_done(struct conn *c)    { (void)c; return CONN_ERROR; }
unsigned resolve_timeout(struct conn *c) { (void)c; return CONN_ERROR; }

unsigned
handshake_succeed(struct conn *c) {
    c->reply     = SOCKS_REPLY_SUCCEEDED;
    c->connected = true;
    return respond(c, 'K', CONN_REPLY_WRITE);
}

unsigned
handshake_fail(struct conn *c, enum socks_reply code) {
    c->reply = code;
    return respond(c, 'F', CONN_REPLY_WRITE);
}

unsigned
reply_write_done(struct conn *c) {
    return c->reply == SOCKS_REPLY_SUCCEEDED ? CONN_COPY : CONN_LINGER;
}

/* ---- connect de juguete: un solo intento ---------------------------------------- */

void
connect_ctx_init(struct connect_ctx *ctx) {
    *ctx = (struct connect_ctx) { .last_error = SOCKS_REPLY_GENERAL_FAILURE };
}

void connect_ctx_destroy(struct connect_ctx *ctx) { (void)ctx; }

void
connect_ctx_set_literal(struct connect_ctx *ctx, const struct sockaddr *sa, socklen_t len) {
    memcpy(&ctx->literal_addr, sa, len);
    ctx->literal.ai_addrlen = len;
}

void
connect_ctx_set_resolved(struct connect_ctx *ctx, struct addrinfo *list) {
    (void)ctx;
    (void)list;
}

unsigned
connect_start(struct conn *c) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd == -1) {
        return handshake_fail(c, SOCKS_REPLY_GENERAL_FAILURE);
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    if(connect(fd, (struct sockaddr *)&c->connect.literal_addr, c->connect.literal.ai_addrlen)
       == -1 && errno != EINPROGRESS) {
        close(fd);
        return handshake_fail(c, SOCKS_REPLY_CONNECTION_REFUSED);
    }
    if(!conn_attach_origin(c, fd)) {
        return handshake_fail(c, SOCKS_REPLY_GENERAL_FAILURE);
    }
    memcpy(&c->origin_addr, &c->connect.literal_addr, c->connect.literal.ai_addrlen);
    conn_set_deadline(c, config_get()->connect_attempt_timeout_ms);
    return CONN_CONNECTING;
}

unsigned
connect_ready(struct conn *c) {
    int err = 0;
    socklen_t len = sizeof(err);
    if(getsockopt(c->origin_fd, SOL_SOCKET, SO_ERROR, &err, &len) == -1 || err != 0) {
        conn_detach_origin(c);
        return handshake_fail(c, SOCKS_REPLY_CONNECTION_REFUSED);
    }
    struct sockaddr_storage peer;
    len = sizeof(peer);
    if(getpeername(c->origin_fd, (struct sockaddr *)&peer, &len) == -1) {
        return CONN_CONNECTING;
    }
    return handshake_succeed(c);
}

unsigned
connect_timeout(struct conn *c) {
    conn_detach_origin(c);
    return handshake_fail(c, SOCKS_REPLY_TTL_EXPIRED);
}

/* ---- Origen de eco ------------------------------------------------------------- */

static int         echo_listener = -1;
static pthread_t   echo_thread;
static atomic_int  echo_active;

static void *
echo_conn(void *arg) {
    const int fd = (int)(intptr_t)arg;
    char buf[8192];
    ssize_t n;
    while((n = recv(fd, buf, sizeof(buf), 0)) > 0) {
        for(ssize_t off = 0; off < n; ) {
            const ssize_t w = send(fd, buf + off, (size_t)(n - off), MSG_NOSIGNAL);
            if(w <= 0) {
                goto done;
            }
            off += w;
        }
    }
done:
    close(fd);
    atomic_fetch_sub(&echo_active, 1);
    return NULL;
}

static void *
echo_accept(void *arg) {
    (void)arg;
    // Pila chica: la prueba de escala tiene cientos de estos hilos.
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    for(;;) {
        const int fd = accept(echo_listener, NULL, NULL);
        if(fd == -1) {
            if(errno == EINTR) {
                continue;
            }
            pthread_attr_destroy(&attr);
            return NULL;
        }
        atomic_fetch_add(&echo_active, 1);
        pthread_t t;
        if(pthread_create(&t, &attr, echo_conn, (void *)(intptr_t)fd) != 0) {
            close(fd);
            atomic_fetch_sub(&echo_active, 1);
        }
    }
}

/** socket que escucha en 127.0.0.1, puerto elegido por el sistema */
static int
listen_loopback(struct sockaddr_in *addr) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_ne(fd, -1);
    *addr = (struct sockaddr_in) { .sin_family = AF_INET };
    addr->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(*addr);
    ck_assert_int_eq(bind(fd, (struct sockaddr *)addr, len), 0);
    ck_assert_int_eq(listen(fd, 128), 0);
    ck_assert_int_eq(getsockname(fd, (struct sockaddr *)addr, &len), 0);
    return fd;
}

/* ---- Proxy --------------------------------------------------------------------- */

#define CLIENTS_CEILING 2000

static fd_selector        selector;
static int                proxy_listener = -1;
static struct sockaddr_in proxy_addr;

/** corre el selector hasta que `done` sea true o pase `timeout_ms`. Retorna `done` */
static bool
run_until(bool (*done)(void *), void *ctx, int64_t timeout_ms) {
    const int64_t limit = clock_now_ms() + timeout_ms;
    while(!done(ctx)) {
        if(clock_now_ms() > limit) {
            return false;
        }
        ck_assert_int_eq(selector_select(selector), SELECTOR_SUCCESS);
        conn_tick(clock_now_ms());
    }
    return true;
}

static bool
no_conns(void *ctx) {
    (void)ctx;
    return conn_count() == 0;
}

static void
setup(void) {
    const struct selector_init conf = {
        .signal         = SIGALRM,
        .select_timeout = { .tv_sec = 0, .tv_nsec = 20 * 1000 * 1000 },
    };
    ck_assert_int_eq(selector_init(&conf), SELECTOR_SUCCESS);
    selector = selector_new(1024);
    ck_assert_ptr_nonnull(selector);

    const struct socks5args args = { .disectors_enabled = false };
    config_init(&args, CLIENTS_CEILING);

    echo_listener = listen_loopback(&echo_addr);
    atomic_store(&echo_active, 0);
    ck_assert_int_eq(pthread_create(&echo_thread, NULL, echo_accept, NULL), 0);

    // Un puerto que nadie escucha: se pide uno y se cierra.
    close(listen_loopback(&closed_addr));

    proxy_listener = listen_loopback(&proxy_addr);
    fcntl(proxy_listener, F_SETFL, fcntl(proxy_listener, F_GETFL, 0) | O_NONBLOCK);
    ck_assert(conn_init(selector, proxy_listener));
}

static bool
echo_idle(void *ctx) {
    (void)ctx;
    return atomic_load(&echo_active) == 0;
}

static void
teardown(void) {
    conn_stop_accepting();
    conn_destroy_all();
    ck_assert_uint_eq(conn_count(), 0);

    // Al cerrarse los túneles, los hilos de eco ven el EOF y terminan.
    const int64_t limit = clock_now_ms() + 2000;
    while(!echo_idle(NULL) && clock_now_ms() < limit) {
        nanosleep(&(struct timespec) { .tv_nsec = 10 * 1000 * 1000 }, NULL);
    }
    shutdown(echo_listener, SHUT_RDWR);
    pthread_join(echo_thread, NULL);
    close(echo_listener);
    close(proxy_listener);
    selector_destroy(selector);
    selector_close();
}

/* ---- Clientes ------------------------------------------------------------------ */

static int
client_connect(void) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd == -1) {
        return -1;
    }
    // Ningún cliente puede colgar la prueba.
    const struct timeval tv = { .tv_sec = 5 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if(connect(fd, (struct sockaddr *)&proxy_addr, sizeof(proxy_addr)) == -1) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool
send_all(int fd, const void *data, size_t n) {
    const uint8_t *p = data;
    while(n > 0) {
        const ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if(w <= 0) {
            return false;
        }
        p += w;
        n -= (size_t)w;
    }
    return true;
}

/** lee hasta `n` bytes o el EOF. Retorna cuántos leyó */
static size_t
recv_all(int fd, void *data, size_t n) {
    uint8_t *p = data;
    size_t got = 0;
    while(got < n) {
        const ssize_t r = recv(fd, p + got, n - got, 0);
        if(r <= 0) {
            break;
        }
        got += (size_t)r;
    }
    return got;
}

/** el proxy cerró: recv retorna 0 (o un error, si llegó un RST) */
static bool
recv_eof(int fd) {
    char b;
    return recv(fd, &b, 1, 0) <= 0;
}

static void
pause_ms(long ms) {
    nanosleep(&(struct timespec) { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000 },
              NULL);
}

/** un cliente en su hilo */
struct client {
    pthread_t   thread;
    void      *(*body)(void *);
    size_t      size;
    atomic_bool finished;
    bool        ok;
    int64_t     elapsed_ms;
};

static void
client_start(struct client *cl) {
    atomic_store(&cl->finished, false);
    cl->ok = false;
    ck_assert_int_eq(pthread_create(&cl->thread, NULL, cl->body, cl), 0);
}

static bool
client_finished(void *ctx) {
    return atomic_load(&((struct client *)ctx)->finished);
}

/** corre el selector hasta que el cliente termine, y lo espera */
static void
client_wait(struct client *cl) {
    ck_assert_msg(run_until(client_finished, cl, 10000), "el cliente no terminó");
    pthread_join(cl->thread, NULL);
}

static void
client_done(struct client *cl, bool ok) {
    cl->ok = ok;
    atomic_store(&cl->finished, true);
}

/** saludo y pedido 'R' en mensajes separados. Retorna el fd del túnel o -1 */
static int
open_tunnel(void) {
    const int fd = client_connect();
    char reply[2];
    if(fd == -1) {
        return -1;
    }
    if(!send_all(fd, "H", 1) || recv_all(fd, reply, 1) != 1 || reply[0] != 'h'
       || !send_all(fd, "R", 1) || recv_all(fd, reply, 1) != 1 || reply[0] != 'K') {
        close(fd);
        return -1;
    }
    return fd;
}

static uint8_t
pattern(size_t i) {
    return (uint8_t)(i * 31 + i / 251);
}

struct writer {
    int    fd;
    size_t size;
    bool   ok;
};

/** envía `size` bytes de patrón y cierra la escritura */
static void *
writer_body(void *arg) {
    struct writer *w = arg;
    uint8_t chunk[4096];
    w->ok = true;
    for(size_t off = 0; off < w->size && w->ok; ) {
        size_t n = w->size - off < sizeof(chunk) ? w->size - off : sizeof(chunk);
        for(size_t i = 0; i < n; i++) {
            chunk[i] = pattern(off + i);
        }
        w->ok = send_all(w->fd, chunk, n);
        off += n;
    }
    shutdown(w->fd, SHUT_WR);
    return NULL;
}

/**
 * Eco de `size` bytes, escribiendo y leyendo a la vez (si no, se traba). El EOF final
 * prueba el cierre parcial en los dos sentidos.
 */
static void *
echo_client_body(void *arg) {
    struct client *cl = arg;
    bool ok = false;
    const int fd = open_tunnel();
    if(fd != -1) {
        struct writer w = { .fd = fd, .size = cl->size };
        pthread_t t;
        if(pthread_create(&t, NULL, writer_body, &w) == 0) {
            ok = true;
            uint8_t chunk[4096];
            size_t got = 0;
            for(;;) {
                const ssize_t r = recv(fd, chunk, sizeof(chunk), 0);
                if(r <= 0) {
                    break;
                }
                for(ssize_t i = 0; i < r; i++) {
                    if(chunk[i] != pattern(got + (size_t)i)) {
                        ok = false;
                    }
                }
                got += (size_t)r;
            }
            pthread_join(t, NULL);
            ok = ok && w.ok && got == cl->size;
        }
        close(fd);
    }
    client_done(cl, ok);
    return NULL;
}

/* ---- Pruebas ------------------------------------------------------------------- */

START_TEST(test_tunnel_large_with_backpressure) {
    // 4 MiB con buffers de 16 KiB: el backpressure tiene que funcionar.
    struct client cl = { .body = echo_client_body, .size = 4 * 1024 * 1024 };
    client_start(&cl);
    client_wait(&cl);
    ck_assert(cl.ok);
    ck_assert(run_until(no_conns, NULL, 2000));
}
END_TEST

START_TEST(test_tunnel_small_buffers) {
    // El mínimo: el túnel tiene que funcionar igual, con más vueltas.
    ck_assert_int_eq(config_set("buffer_size", "1024"), CONFIG_OK);
    struct client cl = { .body = echo_client_body, .size = 300 * 1000 };
    client_start(&cl);
    client_wait(&cl);
    ck_assert(cl.ok);
}
END_TEST

/** todo en un solo envío, antes de leer nada, y cierre de la escritura enseguida */
static void *
leftover_body(void *arg) {
    struct client *cl = arg;
    bool ok = false;
    const int fd = client_connect();
    if(fd != -1) {
        char got[16] = { 0 };
        ok = send_all(fd, "HRhola", 6) && shutdown(fd, SHUT_WR) == 0
          && recv_all(fd, got, sizeof(got)) == 6 && memcmp(got, "hKhola", 6) == 0;
        close(fd);
    }
    client_done(cl, ok);
    return NULL;
}

START_TEST(test_leftover_bytes_and_early_eof) {
    struct client cl = { .body = leftover_body };
    client_start(&cl);
    client_wait(&cl);
    ck_assert(cl.ok);
    ck_assert(run_until(no_conns, NULL, 2000));
}
END_TEST

/** cada byte en su propio segmento, con pausas */
static void *
byte_by_byte_body(void *arg) {
    struct client *cl = arg;
    bool ok = false;
    const int fd = client_connect();
    if(fd != -1) {
        ok = true;
        const char *msg = "HRabc";
        for(size_t i = 0; i < strlen(msg) && ok; i++) {
            ok = send_all(fd, msg + i, 1);
            pause_ms(30);
        }
        char got[5];
        ok = ok && recv_all(fd, got, 5) == 5 && memcmp(got, "hKabc", 5) == 0;
        close(fd);
    }
    client_done(cl, ok);
    return NULL;
}

START_TEST(test_byte_by_byte) {
    struct client cl = { .body = byte_by_byte_body };
    client_start(&cl);
    client_wait(&cl);
    ck_assert(cl.ok);
}
END_TEST

/**
 * Pedido rechazado: llega la respuesta completa y después el cierre. Con `size` en 0
 * lo rechaza el handshake ('F'); si no, falla el connect al origen ('X').
 */
static void *
reject_body(void *arg) {
    struct client *cl = arg;
    bool ok = false;
    const int64_t start = clock_now_ms();
    const int fd = client_connect();
    if(fd != -1) {
        char got[2];
        // La 'R' extra se descarta en LINGER: no debe causar un RST.
        ok = send_all(fd, cl->size == 0 ? "HF" : "HX", 2)
          && recv_all(fd, got, 2) == 2 && memcmp(got, "hF", 2) == 0
          && send_all(fd, "R", 1) && recv_eof(fd);
        close(fd);
    }
    cl->elapsed_ms = clock_now_ms() - start;
    client_done(cl, ok);
    return NULL;
}

/** El EOF llega por el shutdown de CONN_LINGER, no al vencer su plazo. */
#define LINGER_EOF_MAX_MS (CONFIG_LINGER_TIMEOUT_MS / 2)

START_TEST(test_reject_then_linger) {
    struct client cl = { .body = reject_body, .size = 0 };
    client_start(&cl);
    client_wait(&cl);
    ck_assert(cl.ok);
    ck_assert_int_lt(cl.elapsed_ms, LINGER_EOF_MAX_MS);
    ck_assert(run_until(no_conns, NULL, 4000));
}
END_TEST

START_TEST(test_origin_refused) {
    // El connect al origen falla: se suelta su fd y se responde el error.
    struct client cl = { .body = reject_body, .size = 1 };
    client_start(&cl);
    client_wait(&cl);
    ck_assert(cl.ok);
    ck_assert_int_lt(cl.elapsed_ms, LINGER_EOF_MAX_MS);
    ck_assert(run_until(no_conns, NULL, 4000));
}
END_TEST

/** se conecta y no envía nada: el proxy tiene que cerrar al vencer el plazo */
static void *
silent_body(void *arg) {
    struct client *cl = arg;
    bool ok = false;
    const int64_t start = clock_now_ms();
    const int fd = client_connect();
    if(fd != -1) {
        ok = recv_eof(fd);
        close(fd);
    }
    cl->elapsed_ms = clock_now_ms() - start;
    client_done(cl, ok);
    return NULL;
}

START_TEST(test_handshake_timeout) {
    ck_assert_int_eq(config_set("handshake_timeout_ms", "1000"), CONFIG_OK);
    struct client cl = { .body = silent_body };
    client_start(&cl);
    client_wait(&cl);
    ck_assert(cl.ok);
    ck_assert_int_ge(cl.elapsed_ms, 900);
    ck_assert_int_lt(cl.elapsed_ms, 2500);
    ck_assert(run_until(no_conns, NULL, 1000));
}
END_TEST

/** saludo y EOF: el pedido nunca va a llegar */
static void *
eof_mid_handshake_body(void *arg) {
    struct client *cl = arg;
    bool ok = false;
    const int fd = client_connect();
    if(fd != -1) {
        char got;
        ok = send_all(fd, "H", 1) && shutdown(fd, SHUT_WR) == 0
          && recv_all(fd, &got, 1) == 1 && got == 'h' && recv_eof(fd);
        close(fd);
    }
    client_done(cl, ok);
    return NULL;
}

START_TEST(test_eof_mid_handshake) {
    struct client cl = { .body = eof_mid_handshake_body };
    client_start(&cl);
    client_wait(&cl);
    ck_assert(cl.ok);
    ck_assert(run_until(no_conns, NULL, 1000));
}
END_TEST

static bool
count_is(void *ctx) {
    return conn_count() == *(unsigned *)ctx;
}

/** recibió 'h' sin esperar */
static bool
greeted(int fd) {
    char b;
    return recv(fd, &b, 1, MSG_DONTWAIT) == 1 && b == 'h';
}

START_TEST(test_max_clients_pauses_accept) {
    ck_assert_int_eq(config_set("max_clients", "2"), CONFIG_OK);

    // El kernel completa las tres conexiones (backlog) aunque el proxy no acepte.
    int fd[3];
    for(int i = 0; i < 3; i++) {
        fd[i] = client_connect();
        ck_assert_int_ne(fd[i], -1);
        ck_assert(send_all(fd[i], "H", 1));
    }
    unsigned two = 2;
    ck_assert(run_until(count_is, &two, 2000));
    // La tercera no debe aceptarse, y el selector debe esperar su plazo (20 ms) en vez
    // de girar despertado por la conexión pendiente.
    const int64_t until = clock_now_ms() + 200;
    unsigned rounds = 0;
    while(clock_now_ms() < until) {
        selector_select(selector);
        conn_tick(clock_now_ms());
        rounds++;
    }
    ck_assert_uint_lt(rounds, 40);
    ck_assert_uint_eq(conn_count(), 2);
    ck_assert(greeted(fd[0]));
    ck_assert(greeted(fd[1]));
    ck_assert(!greeted(fd[2]));

    // Al irse una, se repone el interés y entra la tercera.
    close(fd[0]);
    const int64_t limit = clock_now_ms() + 2000;
    bool third = false;
    while(!third && clock_now_ms() < limit) {
        selector_select(selector);
        conn_tick(clock_now_ms());
        third = greeted(fd[2]);
    }
    ck_assert(third);
    ck_assert_uint_le(conn_count(), 2);

    close(fd[1]);
    close(fd[2]);
    ck_assert(run_until(no_conns, NULL, 2000));
}
END_TEST

#define MANY 40

static bool
all_finished(void *ctx) {
    struct client *cl = ctx;
    for(int i = 0; i < MANY; i++) {
        if(!atomic_load(&cl[i].finished)) {
            return false;
        }
    }
    return true;
}

START_TEST(test_many_concurrent_tunnels) {
    static struct client cl[MANY];
    for(int i = 0; i < MANY; i++) {
        cl[i] = (struct client) { .body = echo_client_body, .size = 100 * 1000 + (size_t)i };
        client_start(&cl[i]);
    }
    ck_assert(run_until(all_finished, cl, 20000));
    for(int i = 0; i < MANY; i++) {
        pthread_join(cl[i].thread, NULL);
        ck_assert_msg(cl[i].ok, "falló el cliente %d", i);
    }
    ck_assert(run_until(no_conns, NULL, 2000));
}
END_TEST

/**
 * Escala (TODO.md: ≥500 clientes). Por túnel hay cuatro fds en el proceso (cliente,
 * los dos del proxy y el eco): pasan de 1024, el límite de select.
 */
#define SCALE 600

struct scale {
    int         fd[SCALE];
    int         max_fd;
    bool        ok;
    atomic_int  phase;      // 1: todos abiertos y probados; 2: el selector ya contó
};

static bool
scale_phase_1(void *ctx) {
    return atomic_load(&((struct scale *)ctx)->phase) >= 1;
}

static bool
scale_echo(int fd, uint32_t id) {
    uint32_t back;
    return send_all(fd, &id, sizeof(id)) && recv_all(fd, &back, sizeof(back)) == sizeof(back)
        && back == id;
}

static void *
scale_body(void *arg) {
    struct scale *sc = arg;
    int opened = 0;
    sc->ok = true;
    for(; opened < SCALE && sc->ok; opened++) {
        sc->fd[opened] = open_tunnel();
        sc->ok = sc->fd[opened] != -1;
        if(sc->fd[opened] > sc->max_fd) {
            sc->max_fd = sc->fd[opened];
        }
    }
    if(!sc->ok) {
        opened--;
    }
    // Con todos abiertos, cada túnel sigue llevando sus propios bytes.
    for(int i = 0; i < opened && sc->ok; i++) {
        sc->ok = scale_echo(sc->fd[i], (uint32_t)i);
    }
    atomic_store(&sc->phase, 1);
    while(atomic_load(&sc->phase) < 2) {
        pause_ms(1);
    }
    for(int i = 0; i < opened; i++) {
        close(sc->fd[i]);
    }
    return NULL;
}

START_TEST(test_scale) {
    struct rlimit rl;
    ck_assert_int_eq(getrlimit(RLIMIT_NOFILE, &rl), 0);
    const rlim_t need = 4 * SCALE + 64;
    if(rl.rlim_cur < need) {
        ck_assert_msg(rl.rlim_max == RLIM_INFINITY || rl.rlim_max >= need,
                      "el límite duro de fds no alcanza para la prueba");
        rl.rlim_cur = need;
        ck_assert_int_eq(setrlimit(RLIMIT_NOFILE, &rl), 0);
    }

    static struct scale sc;
    sc = (struct scale) { .max_fd = -1 };
    pthread_t t;
    ck_assert_int_eq(pthread_create(&t, NULL, scale_body, &sc), 0);
    ck_assert(run_until(scale_phase_1, &sc, 60000));
    const unsigned open_now = conn_count();
    atomic_store(&sc.phase, 2);
    ck_assert(run_until(no_conns, NULL, 10000));
    pthread_join(t, NULL);

    ck_assert(sc.ok);
    ck_assert_uint_eq(open_now, SCALE);
    ck_assert_int_gt(sc.max_fd, 1024);
}
END_TEST

/** abre un túnel y lo deja abierto hasta que el proxy lo cierre */
static void *
idle_tunnel_body(void *arg) {
    struct client *cl = arg;
    const int fd = open_tunnel();
    // Avisa que el túnel está abierto antes de quedarse esperando.
    client_done(cl, fd != -1);
    if(fd != -1) {
        recv_eof(fd);
        close(fd);
    }
    return NULL;
}

START_TEST(test_idle_timeout) {
    ck_assert_int_eq(config_set("idle_timeout_ms", "1000"), CONFIG_OK);
    struct client cl = { .body = idle_tunnel_body };
    client_start(&cl);
    ck_assert(run_until(client_finished, &cl, 5000));
    ck_assert(cl.ok);
    ck_assert_uint_eq(conn_count(), 1);
    ck_assert(run_until(no_conns, NULL, 3000));
    pthread_join(cl.thread, NULL);
}
END_TEST

START_TEST(test_destroy_all_with_open_tunnels) {
    // Quedan abiertas: teardown las cierra con conn_destroy_all, y ASan revisa fugas.
    struct client cl[3];
    for(int i = 0; i < 3; i++) {
        cl[i] = (struct client) { .body = idle_tunnel_body };
        client_start(&cl[i]);
        ck_assert(run_until(client_finished, &cl[i], 5000));
        ck_assert(cl[i].ok);
    }
    ck_assert_uint_eq(conn_count(), 3);
    conn_destroy_all();
    ck_assert_uint_eq(conn_count(), 0);
    for(int i = 0; i < 3; i++) {
        pthread_join(cl[i].thread, NULL);
    }
}
END_TEST

static Suite *
suite(void) {
    Suite *s  = suite_create("conn");
    TCase *tc = tcase_create("conn");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_set_timeout(tc, 60);

    tcase_add_test(tc, test_tunnel_large_with_backpressure);
    tcase_add_test(tc, test_tunnel_small_buffers);
    tcase_add_test(tc, test_leftover_bytes_and_early_eof);
    tcase_add_test(tc, test_byte_by_byte);
    tcase_add_test(tc, test_reject_then_linger);
    tcase_add_test(tc, test_origin_refused);
    tcase_add_test(tc, test_handshake_timeout);
    tcase_add_test(tc, test_eof_mid_handshake);
    tcase_add_test(tc, test_max_clients_pauses_accept);
    tcase_add_test(tc, test_many_concurrent_tunnels);
    tcase_add_test(tc, test_scale);
    tcase_add_test(tc, test_idle_timeout);
    tcase_add_test(tc, test_destroy_all_with_open_tunnels);
    suite_add_tcase(s, tc);
    return s;
}

int
main(void) {
    SRunner *sr = srunner_create(suite());
    // CK_ENV: como CK_NORMAL, salvo que CK_VERBOSITY indique otra cosa.
    srunner_run_all(sr, CK_ENV);
    const int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
