/**
 * socks_test.c - SOCKSv5 de punta a punta, dentro del proceso: conn.c, copy.c, handshake.c,
 * connect.c, el selector, metrics y access.log reales. Solo el resolver sigue siendo stub
 * (Hito 2), así que se pide siempre una IP.
 *
 * Este hilo corre el selector, como main.c. Cada cliente es un hilo con un socket bloqueante
 * que habla SOCKS byte a byte; el origen es un eco que anota desde qué dirección le llega
 * cada conexión (lo que el proxy tiene que informar como BND, RFC 1928 §6).
 *
 * La estructura del arnés sigue la de conn_test.c (contratos.md §11). Ningún hilo sobrevive
 * a su caso, ni siquiera cuando el caso falla: antes de verificar se destraban sus sockets y
 * se los espera con pthread_join. Con CK_FORK=no (valgrind) todos los casos comparten el
 * proceso, y un hilo vivo escribiría en la pila de un caso terminado (R-24). Lo mismo vale
 * para la preparación: si setup() falla, check no llama a teardown(), así que setup() libera
 * lo que ya adquirió antes de informar la falla (R-25).
 */
#include <check.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "access_log.h"
#include "clock.h"
#include "config.h"
#include "conn.h"
#include "metrics.h"
#include "policy.h"
#include "resolver.h"
#include "selector.h"
#include "tests.h"
#include "users.h"

/* ---- Origen de eco ------------------------------------------------------------- */

/*
 * Cada conexión aceptada tiene su hilo, registrado (no detached): teardown cierra los
 * sockets que queden y espera a todos, así ninguno sigue vivo en el caso siguiente.
 */
#define ECHO_MAX 32

static int                echo_listener = -1;
static struct sockaddr_in echo_addr;
static pthread_t          echo_thread;
static atomic_int         echo_accepted;
static pthread_mutex_t    echo_mutex = PTHREAD_MUTEX_INITIALIZER;
/** dirección del otro extremo de la última conexión aceptada */
static struct sockaddr_in echo_last_peer;
static struct {
    pthread_t thread;
    int       fd;           /* -1 cuando el hilo ya lo cerró */
} echo_workers[ECHO_MAX];
static int                echo_nworkers;

static void *
echo_conn(void *arg) {
    const int slot = (int)(intptr_t)arg;
    pthread_mutex_lock(&echo_mutex);
    const int fd = echo_workers[slot].fd;
    pthread_mutex_unlock(&echo_mutex);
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
    pthread_mutex_lock(&echo_mutex);
    close(fd);
    echo_workers[slot].fd = -1;
    pthread_mutex_unlock(&echo_mutex);
    return NULL;
}

static void *
echo_accept(void *arg) {
    (void)arg;
    for(;;) {
        struct sockaddr_in peer;
        socklen_t len = sizeof(peer);
        const int fd = accept(echo_listener, (struct sockaddr *)&peer, &len);
        if(fd == -1) {
            if(errno == EINTR) {
                continue;
            }
            return NULL;            /* teardown hizo shutdown del socket pasivo */
        }
        pthread_mutex_lock(&echo_mutex);
        echo_last_peer = peer;
        atomic_fetch_add(&echo_accepted, 1);
        const int slot = echo_nworkers;
        if(slot == ECHO_MAX) {
            close(fd);
        } else {
            echo_workers[slot].fd = fd;
            if(pthread_create(&echo_workers[slot].thread, NULL, echo_conn,
                              (void *)(intptr_t)slot) == 0) {
                echo_nworkers++;
            } else {
                close(fd);
            }
        }
        pthread_mutex_unlock(&echo_mutex);
    }
}

/** el hilo que acepta en el eco está corriendo */
static bool echo_running;

/** deja de aceptar, destraba los sockets que queden y espera a todos los hilos del eco */
static void
echo_stop(void) {
    if(!echo_running) {
        return;
    }
    echo_running = false;
    shutdown(echo_listener, SHUT_RDWR);
    pthread_join(echo_thread, NULL);
    pthread_mutex_lock(&echo_mutex);
    for(int k = 0; k < echo_nworkers; k++) {
        if(echo_workers[k].fd != -1) {
            shutdown(echo_workers[k].fd, SHUT_RDWR);
        }
    }
    const int n = echo_nworkers;
    pthread_mutex_unlock(&echo_mutex);
    for(int k = 0; k < n; k++) {
        pthread_join(echo_workers[k].thread, NULL);
    }
    echo_nworkers = 0;
}

static struct sockaddr_in
echo_peer(void) {
    pthread_mutex_lock(&echo_mutex);
    const struct sockaddr_in p = echo_last_peer;
    pthread_mutex_unlock(&echo_mutex);
    return p;
}

/** socket que escucha en 127.0.0.1, puerto elegido por el sistema; -1 si no se pudo */
static int
listen_loopback(struct sockaddr_in *addr, int backlog) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd == -1) {
        return -1;
    }
    *addr = (struct sockaddr_in) { .sin_family = AF_INET };
    addr->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(*addr);
    if(bind(fd, (struct sockaddr *)addr, len) == -1 || listen(fd, backlog) == -1
       || getsockname(fd, (struct sockaddr *)addr, &len) == -1) {
        close(fd);
        return -1;
    }
    return fd;
}

/* ---- Proxy --------------------------------------------------------------------- */

static fd_selector        selector;
static int                proxy_listener = -1;
static struct sockaddr_in proxy_addr;
/** "administración": solo se registra en la política; nadie tiene que llegar a conectarse */
static int                mng_listener = -1;
static struct sockaddr_in mng_addr;
static char               log_path[] = "/tmp/socks_test_XXXXXX";
/** destino que no responde (y el socket que llena su cola): los cierra teardown, aunque el
 *  caso falle antes de llegar al final */
static int                slow_listener = -1, slow_filler = -1;

/** el selector falló en algún run_until: se verifica después de esperar a los hilos */
static bool selector_failed;

/**
 * Corre el selector hasta que `done` sea true o pase `timeout_ms`. No verifica nada: con un
 * cliente vivo, una aserción acá cortaría el caso sin esperarlo (R-24).
 */
static bool
run_until(bool (*done)(void *), void *ctx, int64_t timeout_ms) {
    const int64_t limit = clock_now_ms() + timeout_ms;
    while(!done(ctx)) {
        if(clock_now_ms() > limit) {
            return false;
        }
        if(selector_select(selector) != SELECTOR_SUCCESS) {
            selector_failed = true;
            return false;
        }
        conn_tick(clock_now_ms());
    }
    return true;
}

/* Lo que setup() ya adquirió. release() libera exactamente eso, en orden inverso. */
static bool selector_ready, log_ready, users_ready, resolver_ready, conn_ready;

static void
release(void) {
    if(resolver_ready) {
        // Primero, como en main.c (contratos.md §9): después nadie más notifica al selector
        // y conn_destroy_all() puede dar por inválidos los jobs.
        resolver_destroy();
        resolver_ready = false;
    }
    if(conn_ready) {
        conn_stop_accepting();
        conn_destroy_all();
        conn_ready = false;
    }
    echo_stop();
    int *fds[] = { &slow_filler, &slow_listener, &proxy_listener, &mng_listener, &echo_listener };
    for(size_t k = 0; k < N(fds); k++) {
        if(*fds[k] != -1) {
            close(*fds[k]);
            *fds[k] = -1;
        }
    }
    policy_set_management(NULL);
    if(users_ready) {
        users_destroy();
        users_ready = false;
    }
    if(log_ready) {
        access_log_destroy();
        unlink(log_path);
        log_ready = false;
    }
    if(selector != NULL) {
        selector_destroy(selector);
        selector = NULL;
    }
    if(selector_ready) {
        selector_close();
        selector_ready = false;
    }
}

/** setup() no puede verificar con recursos tomados: libera y después informa */
#define SETUP_CHECK(cond, msg) do {                 \
        if(!(cond)) {                               \
            release();                              \
            ck_abort_msg("setup: %s", (msg));       \
        }                                           \
    } while(0)

static void
setup(void) {
    selector_failed = false;
    selector_ready = log_ready = users_ready = resolver_ready = conn_ready = echo_running = false;
    selector = NULL;
    echo_listener = mng_listener = proxy_listener = slow_listener = slow_filler = -1;
    echo_nworkers = 0;
    atomic_store(&echo_accepted, 0);

    const struct selector_init conf = {
        .signal         = SIGALRM,
        .select_timeout = { .tv_sec = 0, .tv_nsec = 20 * 1000 * 1000 },
    };
    SETUP_CHECK(selector_init(&conf) == SELECTOR_SUCCESS, "selector_init");
    selector_ready = true;
    selector = selector_new(1024);
    SETUP_CHECK(selector != NULL, "selector_new");

    const struct socks5args args = { .disectors_enabled = false };
    config_init(&args, 500);
    SETUP_CHECK(config_set("allow_no_auth", "true") == CONFIG_OK, "allow_no_auth");
    metrics_init();
    strcpy(log_path, "/tmp/socks_test_XXXXXX");
    const int lf = mkstemp(log_path);
    SETUP_CHECK(lf != -1, "mkstemp");
    close(lf);
    log_ready = access_log_init(log_path);
    if(!log_ready) {
        unlink(log_path);
    }
    SETUP_CHECK(log_ready, "access_log_init");
    users_ready = users_init();
    SETUP_CHECK(users_ready, "users_init");
    SETUP_CHECK(users_add("juan", "s3cr3t") == USERS_OK, "users_add");
    // Después del selector: los hilos heredan su máscara (resolver.h).
    resolver_ready = resolver_init(2, 16);
    SETUP_CHECK(resolver_ready, "resolver_init");

    echo_listener = listen_loopback(&echo_addr, 128);
    SETUP_CHECK(echo_listener != -1, "socket del eco");
    mng_listener = listen_loopback(&mng_addr, 4);
    SETUP_CHECK(mng_listener != -1, "socket de la administración");
    policy_set_management((const struct sockaddr *)&mng_addr);
    proxy_listener = listen_loopback(&proxy_addr, 128);
    SETUP_CHECK(proxy_listener != -1
                && fcntl(proxy_listener, F_SETFL, fcntl(proxy_listener, F_GETFL, 0) | O_NONBLOCK) != -1,
                "socket del proxy");
    conn_ready = conn_init(selector, proxy_listener);
    SETUP_CHECK(conn_ready, "conn_init");

    // El hilo del eco, al final: lo único que setup() no puede deshacer sin esperarlo.
    echo_running = pthread_create(&echo_thread, NULL, echo_accept, NULL) == 0;
    SETUP_CHECK(echo_running, "hilo del eco");
}

static void
teardown(void) {
    release();
    ck_assert_uint_eq(conn_count(), 0);
    ck_assert_msg(!selector_failed, "selector_select falló");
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

static void
pause_ms(long ms) {
    nanosleep(&(struct timespec) { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000 },
              NULL);
}

#define SOCKS_REQUEST_MAX (3 + 3 + 2 * 255 + 4 + 1 + 255 + 2)

/**
 * Saludo, autenticación y CONNECT a `dst`, todo seguido. Sin `user`, ofrece 0x00 y no se
 * autentica; con `user`, ofrece solo 0x02 y manda la subnegociación (RFC 1929). Con `fqdn`,
 * el destino es ese nombre (ATYP 0x03) y el puerto de `dst`.
 */
static size_t
socks_request(uint8_t out[SOCKS_REQUEST_MAX], const struct sockaddr_in *dst,
              const char *user, const char *pass, const char *fqdn) {
    size_t n = 0;
    out[n++] = 0x05;
    out[n++] = 0x01;
    out[n++] = user == NULL ? 0x00 : 0x02;
    if(user != NULL) {
        const size_t ulen = strlen(user), plen = strlen(pass);
        out[n++] = 0x01;
        out[n++] = (uint8_t)ulen;
        memcpy(out + n, user, ulen);
        n += ulen;
        out[n++] = (uint8_t)plen;
        memcpy(out + n, pass, plen);
        n += plen;
    }
    out[n++] = 0x05; out[n++] = 0x01; out[n++] = 0x00;
    if(fqdn != NULL) {
        const size_t len = strlen(fqdn);
        out[n++] = 0x03;
        out[n++] = (uint8_t)len;
        memcpy(out + n, fqdn, len);
        n += len;
    } else {
        out[n++] = 0x01;
        memcpy(out + n, &dst->sin_addr, 4);
        n += 4;
    }
    memcpy(out + n, &dst->sin_port, 2);
    n += 2;
    return n;
}

#ifndef CLIENT_WAIT_MS
#define CLIENT_WAIT_MS 10000    /* se puede achicar al compilar, para probar el arnés */
#endif

/** un cliente en su hilo: lo que hizo queda en sus campos para verificar después */
struct client {
    pthread_t          thread;
    pthread_mutex_t    fd_mutex;
    int                fd;          /* -1 si no está abierto; lo protege fd_mutex */
    void            *(*body)(void *);
    struct sockaddr_in dst;
    size_t             size;        /* bytes por el túnel */
    bool               fragment;    /* saludo y pedido de a un byte */
    bool               pipeline;    /* datos en el mismo envío que el pedido */
    bool               leave;       /* se va sin esperar la respuesta */
    const char        *user;        /* NULL: sin autenticación */
    const char        *pass;
    const char        *fqdn;        /* NULL: destino IPv4 literal */
    atomic_bool        finished;
    /* resultados */
    uint8_t            hello_reply[2];
    uint8_t            auth_reply[2];
    uint8_t            reply[10];
    size_t             reply_len;
    bool               tunnel_ok;
    bool               eof;         /* el proxy cerró ordenadamente (recv 0) */
    int64_t            sent_at;     /* clock_now_ms al terminar de enviar el pedido */
    int64_t            reply_at;    /* clock_now_ms al recibir la respuesta completa */
};

/** lo llama el hilo del cliente: cierra su socket */
static void
client_close(struct client *cl) {
    pthread_mutex_lock(&cl->fd_mutex);
    if(cl->fd != -1) {
        close(cl->fd);
        cl->fd = -1;
    }
    pthread_mutex_unlock(&cl->fd_mutex);
}

/** lo llama la prueba si el cliente no termina: destraba su recv o send */
static void
client_abort(struct client *cl) {
    pthread_mutex_lock(&cl->fd_mutex);
    if(cl->fd != -1) {
        shutdown(cl->fd, SHUT_RDWR);
    }
    pthread_mutex_unlock(&cl->fd_mutex);
}

static void
client_start(struct client *cl) {
    atomic_store(&cl->finished, false);
    cl->fd = -1;
    ck_assert_int_eq(pthread_mutex_init(&cl->fd_mutex, NULL), 0);
    ck_assert_int_eq(pthread_create(&cl->thread, NULL, cl->body, cl), 0);
}

static bool
client_finished(void *ctx) {
    return atomic_load(&((struct client *)ctx)->finished);
}

/**
 * Corre el selector hasta que el cliente termine. Si no termina a tiempo, destraba su socket.
 * Siempre lo espera con pthread_join ANTES de verificar: si la aserción cortara el caso con
 * el hilo vivo, este seguiría escribiendo en `cl`, que vive en la pila del caso (R-24).
 */
static void
client_wait(struct client *cl) {
    const bool finished = run_until(client_finished, cl, CLIENT_WAIT_MS);
    if(!finished) {
        client_abort(cl);
    }
    pthread_join(cl->thread, NULL);
    pthread_mutex_destroy(&cl->fd_mutex);
    ck_assert_msg(!selector_failed, "selector_select falló");
    ck_assert_msg(finished, "el cliente no terminó en %d ms", CLIENT_WAIT_MS);
}

static void *
socks_client(void *arg) {
    struct client *cl = arg;
    uint8_t *data = NULL;
    const int fd = client_connect();
    if(fd == -1) {
        goto out;
    }
    pthread_mutex_lock(&cl->fd_mutex);
    cl->fd = fd;
    pthread_mutex_unlock(&cl->fd_mutex);
    uint8_t req[SOCKS_REQUEST_MAX];
    const size_t n = socks_request(req, &cl->dst, cl->user, cl->pass, cl->fqdn);
    if(cl->size > 0) {
        data = malloc(cl->size);
        for(size_t i = 0; i < cl->size; i++) {
            data[i] = (uint8_t)(i * 31 + 7);
        }
    }
    bool sent;
    if(cl->fragment) {
        sent = true;
        for(size_t i = 0; i < n && sent; i++) {
            sent = send_all(fd, req + i, 1);
            pause_ms(5);
        }
    } else if(cl->pipeline && data != NULL) {
        uint8_t *all = malloc(n + cl->size);
        memcpy(all, req, n);
        memcpy(all + n, data, cl->size);
        sent = send_all(fd, all, n + cl->size);
        free(all);
    } else {
        sent = send_all(fd, req, n);
    }
    if(!sent) {
        goto out;
    }
    cl->sent_at = clock_now_ms();
    if(cl->leave) {
        goto out;               /* se va sin esperar la respuesta */
    }
    if(recv_all(fd, cl->hello_reply, 2) != 2) {
        goto out;
    }
    if(cl->user != NULL && recv_all(fd, cl->auth_reply, 2) != 2) {
        goto out;
    }
    cl->reply_len = recv_all(fd, cl->reply, sizeof(cl->reply));
    cl->reply_at  = clock_now_ms();
    if(cl->reply_len == sizeof(cl->reply) && cl->reply[1] == 0x00 && data != NULL) {
        if(!cl->pipeline && !send_all(fd, data, cl->size)) {
            goto out;
        }
        uint8_t *back = malloc(cl->size);
        cl->tunnel_ok = recv_all(fd, back, cl->size) == cl->size
                        && memcmp(back, data, cl->size) == 0;
        free(back);
        shutdown(fd, SHUT_WR);
    }
    char b;
    cl->eof = recv(fd, &b, 1, 0) == 0;
out:
    client_close(cl);
    free(data);
    atomic_store(&cl->finished, true);
    return NULL;
}

/**
 * El proxy ya aceptó la conexión del cliente y la cerró. No alcanza con conn_count() == 0:
 * un cliente que se va enseguida termina antes de que el selector acepte su conexión, y la
 * cuenta da 0 sin que el pedido se haya procesado (R-26).
 */
static bool
proxy_done(void *ctx) {
    struct metrics_snapshot m;
    metrics_get(&m);
    return m.conns_total > *(const uint64_t *)ctx && conn_count() == 0;
}

static void
run_client(struct client *cl) {
    struct metrics_snapshot m;
    metrics_get(&m);
    const uint64_t before = m.conns_total;
    cl->body = socks_client;
    client_start(cl);
    client_wait(cl);
    ck_assert_msg(run_until(proxy_done, (void *)&before, 5000) && !selector_failed,
                  "el proxy no aceptó y cerró la conexión del cliente");
}

/* ---- Verificaciones ------------------------------------------------------------- */

/** VER, REP, RSV = 0 y ATYP = IPv4 (RFC 1928 §6). Con error, BND = 0.0.0.0:0 (decisión 14) */
#define ASSERT_REPLY(cl, code) do {                                               \
        static const uint8_t zero_[6] = { 0 };                                    \
        ck_assert_uint_eq((cl)->hello_reply[0], 0x05);                            \
        ck_assert_uint_eq((cl)->hello_reply[1], (cl)->user == NULL ? 0x00 : 0x02); \
        if((cl)->user != NULL) {                                                  \
            ck_assert_uint_eq((cl)->auth_reply[0], 0x01);                         \
            ck_assert_uint_eq((cl)->auth_reply[1], 0x00);                         \
        }                                                                         \
        ck_assert_uint_eq((cl)->reply_len, 10);                                   \
        ck_assert_uint_eq((cl)->reply[0], 0x05);                                  \
        ck_assert_uint_eq((cl)->reply[1], (code));                                \
        ck_assert_uint_eq((cl)->reply[2], 0x00);                                  \
        ck_assert_uint_eq((cl)->reply[3], 0x01);                                  \
        if((code) != 0x00) {                                                      \
            ck_assert_mem_eq(&(cl)->reply[4], zero_, 6);                          \
        }                                                                         \
    } while(0)

/*
 * Destino que no responde: un socket pasivo con la cola llena. Linux descarta el SYN y el
 * connect() queda en curso, siempre que net.ipv4.tcp_abort_on_overflow valga 0 (el valor por
 * defecto); con 1 respondería un RST y el resultado sería 0x05. Se verifica antes de usarlo.
 */
static void
unresponsive_destination(struct sockaddr_in *addr) {
    FILE *f = fopen("/proc/sys/net/ipv4/tcp_abort_on_overflow", "r");
    ck_assert_msg(f != NULL, "no se pudo leer net.ipv4.tcp_abort_on_overflow: la prueba "
                             "necesita saber si Linux descarta el SYN con la cola llena");
    int abort_on_overflow = -1;
    const int read = fscanf(f, "%d", &abort_on_overflow);
    fclose(f);
    ck_assert_msg(read == 1, "net.ipv4.tcp_abort_on_overflow no tiene un número");
    ck_assert_msg(abort_on_overflow == 0,
                  "net.ipv4.tcp_abort_on_overflow = %d: con la cola llena el kernel "
                  "respondería RST (0x05), no dejaría el SYN sin respuesta", abort_on_overflow);
    slow_listener = listen_loopback(addr, 0);
    ck_assert_int_ne(slow_listener, -1);
    slow_filler   = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_eq(connect(slow_filler, (struct sockaddr *)addr, sizeof(*addr)), 0);
}

static struct metrics_snapshot
snapshot(void) {
    struct metrics_snapshot m;
    metrics_get(&m);
    return m;
}

/** cantidad de líneas de access.log con `event` en la columna 2 y, si no es NULL, `col7`
 *  en la columna 7 y `code` en la 8 */
static int
log_count(const char *event, const char *col7, const char *code) {
    access_log_flush();
    FILE *f = fopen(log_path, "r");
    ck_assert_ptr_nonnull(f);
    char line[1024];
    int n = 0;
    while(fgets(line, sizeof(line), f) != NULL) {
        char *cols[12] = { 0 };
        int k = 0;
        char *save = NULL;
        for(char *t = strtok_r(line, "\t\n", &save); t != NULL && k < 12;
            t = strtok_r(NULL, "\t\n", &save)) {
            cols[k++] = t;          /* ninguna columna es vacía: lo que falta es "-" */
        }
        if(k < 8 || strcmp(cols[1], event) != 0) {
            continue;
        }
        if((col7 == NULL || strcmp(cols[6], col7) == 0) && (code == NULL || strcmp(cols[7], code) == 0)) {
            n++;
        }
    }
    fclose(f);
    return n;
}

/** cantidad de líneas de access.log con `event` en la columna 2 y `user` en la 4 */
static int
log_user_count(const char *event, const char *user) {
    access_log_flush();
    FILE *f = fopen(log_path, "r");
    ck_assert_ptr_nonnull(f);
    char line[1024];
    int n = 0;
    while(fgets(line, sizeof(line), f) != NULL) {
        char *cols[4] = { 0 };
        int k = 0;
        char *save = NULL;
        for(char *t = strtok_r(line, "\t\n", &save); t != NULL && k < 4;
            t = strtok_r(NULL, "\t\n", &save)) {
            cols[k++] = t;
        }
        if(k == 4 && strcmp(cols[1], event) == 0 && strcmp(cols[3], user) == 0) {
            n++;
        }
    }
    fclose(f);
    return n;
}

static void
addr_str(const struct sockaddr_in *a, char *out, size_t size) {
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &a->sin_addr, ip, sizeof(ip));
    snprintf(out, size, "%s:%u", ip, ntohs(a->sin_port));
}

/* ---- Pruebas ------------------------------------------------------------------- */

/*
 * Túnel con un origen real: 05 00, BND = la dirección desde la que el eco vio llegar la
 * conexión (IP y puerto), 64 KiB de ida y vuelta, y un cierre ordenado. Métricas y registro
 * cuadran: un éxito, un túnel, CONNECT = CLOSE con la IP del eco en la columna 7.
 */
START_TEST(test_tunnel_with_real_bnd) {
    struct client cl = { .dst = echo_addr, .size = 64 * 1024 };
    run_client(&cl);

    ASSERT_REPLY(&cl, 0x00);
    const struct sockaddr_in peer = echo_peer();
    ck_assert_mem_eq(&cl.reply[4], &peer.sin_addr, 4);
    ck_assert_mem_eq(&cl.reply[8], &peer.sin_port, 2);
    ck_assert(cl.tunnel_ok);
    ck_assert(cl.eof);
    const struct metrics_snapshot m = snapshot();
    ck_assert_uint_eq(m.replies[0x00], 1);
    ck_assert_uint_eq(m.tunnels_total, 1);
    ck_assert_uint_eq(m.conns_current, 0);
    char echo[32];
    addr_str(&echo_addr, echo, sizeof(echo));
    ck_assert_int_eq(log_count("CONNECT", echo, "00"), 1);
    ck_assert_int_eq(log_count("CLOSE", echo, "00"), 1);
}
END_TEST

/* saludo y pedido de a un byte: el mismo resultado (E/S y fragmentación) */
START_TEST(test_fragmented_handshake) {
    struct client cl = { .dst = echo_addr, .size = 4096, .fragment = true };
    run_client(&cl);

    ASSERT_REPLY(&cl, 0x00);
    ck_assert(cl.tunnel_ok);
    ck_assert(cl.eof);
}
END_TEST

/*
 * Datos pegados al pedido, en el mismo envío: los bytes que sobran del handshake son del
 * túnel y llegan al origen (contratos.md §4, "Bytes que sobran").
 */
START_TEST(test_pipelined_data_reaches_origin) {
    struct client cl = { .dst = echo_addr, .size = 4096, .pipeline = true };
    run_client(&cl);

    ASSERT_REPLY(&cl, 0x00);
    ck_assert(cl.tunnel_ok);
    ck_assert(cl.eof);
}
END_TEST

/* puerto cerrado: 05 05 y cierre ordenado (LINGER, sin RST); registra REJECT 05 */
START_TEST(test_closed_port) {
    struct sockaddr_in closed;
    const int tmp = listen_loopback(&closed, 1);    /* un puerto en el que nadie escucha */
    ck_assert_int_ne(tmp, -1);
    close(tmp);
    struct client cl = { .dst = closed };
    run_client(&cl);

    ASSERT_REPLY(&cl, 0x05);
    ck_assert(cl.eof);
    ck_assert_uint_eq(snapshot().replies[0x05], 1);
    char dst[32];
    addr_str(&closed, dst, sizeof(dst));
    ck_assert_int_eq(log_count("REJECT", dst, "05"), 1);
    ck_assert_int_eq(log_count("CONNECT", NULL, NULL), 0);
}
END_TEST

/* la propia administración: 05 02, y nadie llegó a conectarse a ella (decisión 15) */
START_TEST(test_management_denied) {
    struct client cl = { .dst = mng_addr };
    run_client(&cl);

    ASSERT_REPLY(&cl, 0x02);
    ck_assert(cl.eof);
    struct pollfd p = { .fd = mng_listener, .events = POLLIN };
    ck_assert_int_eq(poll(&p, 1, 0), 0);            /* ninguna conexión pendiente */
    char dst[32];
    addr_str(&mng_addr, dst, sizeof(dst));
    ck_assert_int_eq(log_count("REJECT", dst, "02"), 1);
}
END_TEST

/*
 * Un destino que no responde: 05 06. Con 1 s por intento, se mide desde que el cliente
 * terminó de enviar el pedido hasta que recibió la respuesta: no antes de 1 s; el máximo
 * teórico es 1 s + el barrido de conn_tick() (250 ms) + la espera del selector (20 ms) +
 * planificación. La cota de 2 s deja margen para valgrind. El EOF se verifica aparte.
 */
START_TEST(test_unresponsive_destination) {
    ck_assert_int_eq(config_set("connect_attempt_timeout_ms", "1000"), CONFIG_OK);
    struct sockaddr_in slow;
    unresponsive_destination(&slow);
    struct client cl = { .dst = slow };
    run_client(&cl);

    ASSERT_REPLY(&cl, 0x06);
    const int64_t reply_ms = cl.reply_at - cl.sent_at;
    ck_assert_int_ge(reply_ms, 1000);
    ck_assert_int_lt(reply_ms, 2000);
    ck_assert(cl.eof);
    ck_assert_uint_eq(snapshot().replies[0x06], 1);
}
END_TEST

/*
 * El cliente se va apenas envía el pedido, sin esperar la respuesta. Lo que se garantiza: el
 * proxy procesa el pedido igual, intenta, vence, arma y cuenta la respuesta aunque no haya a
 * quién enviarla, y libera la conexión; sin túnel ni CONNECT. La prueba no fija en qué
 * estado estaba el proxy cuando el cliente se fue (en CONNECTING no se lee al cliente:
 * contratos.md §4).
 */
START_TEST(test_client_leaves_before_reply) {
    ck_assert_int_eq(config_set("connect_attempt_timeout_ms", "1000"), CONFIG_OK);
    struct sockaddr_in slow;
    unresponsive_destination(&slow);
    struct client cl = { .dst = slow, .leave = true };
    run_client(&cl);

    const struct metrics_snapshot m = snapshot();
    ck_assert_uint_eq(m.replies[0x06], 1);
    ck_assert_int_eq(log_count("REJECT", NULL, "06"), 1);
    ck_assert_uint_eq(m.conns_current, 0);
    ck_assert_uint_eq(m.tunnels_total, 0);
    ck_assert_int_eq(log_count("CONNECT", NULL, NULL), 0);
}
END_TEST

/*
 * Varios casos seguidos en el mismo proxy: las cuentas cuadran al final (contratos.md §8):
 * CONNECT = CLOSE, una respuesta por pedido, ninguna conexión abierta.
 */
START_TEST(test_counts_add_up) {
    struct sockaddr_in closed;
    const int tmp = listen_loopback(&closed, 1);    /* un puerto en el que nadie escucha */
    ck_assert_int_ne(tmp, -1);
    close(tmp);
    struct client ok1 = { .dst = echo_addr, .size = 1024 };
    struct client ok2 = { .dst = echo_addr, .size = 1024, .fragment = true };
    struct client ref = { .dst = closed };
    struct client adm = { .dst = mng_addr };
    run_client(&ok1);
    run_client(&ref);
    run_client(&ok2);
    run_client(&adm);

    const struct metrics_snapshot m = snapshot();
    ck_assert_uint_eq(m.replies[0x00], 2);
    ck_assert_uint_eq(m.replies[0x05], 1);
    ck_assert_uint_eq(m.replies[0x02], 1);
    ck_assert_uint_eq(m.tunnels_total, 2);
    ck_assert_uint_eq(m.conns_current, 0);
    ck_assert_int_eq(log_count("CONNECT", NULL, NULL), 2);
    ck_assert_int_eq(log_count("CLOSE", NULL, NULL), 2);
    ck_assert_int_eq(log_count("REJECT", NULL, NULL), 2);
    ck_assert_int_eq(atomic_load(&echo_accepted), 2);
}
END_TEST

/*
 * Con usuario y contraseña (RFC 1929): 05 02, 01 00 y el mismo túnel. El registro lleva el
 * usuario en CONNECT y en CLOSE; ninguna autenticación fallida.
 */
START_TEST(test_auth_tunnel) {
    struct client cl = { .dst = echo_addr, .size = 4096, .user = "juan", .pass = "s3cr3t" };
    run_client(&cl);

    ASSERT_REPLY(&cl, 0x00);
    ck_assert(cl.tunnel_ok);
    ck_assert(cl.eof);
    ck_assert_uint_eq(snapshot().auth_failed, 0);
    ck_assert_int_eq(log_user_count("CONNECT", "juan"), 1);
    ck_assert_int_eq(log_user_count("CLOSE", "juan"), 1);
    ck_assert_int_eq(log_count("AUTH_FAIL", NULL, NULL), 0);
}
END_TEST

/* la autenticación de a un byte: el mismo resultado */
START_TEST(test_auth_fragmented) {
    struct client cl = { .dst = echo_addr, .size = 1024, .fragment = true,
                         .user = "juan", .pass = "s3cr3t" };
    run_client(&cl);

    ASSERT_REPLY(&cl, 0x00);
    ck_assert(cl.tunnel_ok);
    ck_assert(cl.eof);
}
END_TEST

/*
 * Contraseña equivocada: 01 01 y cierre ordenado (RFC 1929 §2, decisión 22). El pedido que
 * llegó pegado se descarta: nadie se conecta al eco y no hay respuesta 05 xx. Se cuenta una
 * autenticación fallida y se registra AUTH_FAIL con el nombre que se intentó.
 */
START_TEST(test_auth_rejected) {
    struct client cl = { .dst = echo_addr, .size = 1024, .user = "juan", .pass = "mala" };
    run_client(&cl);

    ck_assert_uint_eq(cl.hello_reply[0], 0x05);
    ck_assert_uint_eq(cl.hello_reply[1], 0x02);
    ck_assert_uint_eq(cl.auth_reply[0], 0x01);
    ck_assert_uint_eq(cl.auth_reply[1], 0x01);
    ck_assert_uint_eq(cl.reply_len, 0);
    ck_assert(cl.eof);
    const struct metrics_snapshot m = snapshot();
    ck_assert_uint_eq(m.auth_failed, 1);
    ck_assert_uint_eq(m.tunnels_total, 0);
    ck_assert_int_eq(log_user_count("AUTH_FAIL", "juan"), 1);
    ck_assert_int_eq(log_count("CONNECT", NULL, NULL), 0);
    ck_assert_int_eq(log_count("REJECT", NULL, NULL), 0);
    ck_assert_int_eq(atomic_load(&echo_accepted), 0);
}
END_TEST

/*
 * Destino por nombre (paso 4c, transitorio): "127.0.0.1" como FQDN pasa por el pool del
 * resolver (getaddrinfo lo resuelve sin DNS), el aviso llega a conn.c y resolve_done
 * retira el job y responde 0x01; nadie se conecta al eco. Con el paso 4d, será un túnel.
 */
START_TEST(test_fqdn_goes_through_resolver) {
    struct client cl = { .dst = echo_addr, .fqdn = "127.0.0.1" };
    run_client(&cl);

    ASSERT_REPLY(&cl, 0x01);
    ck_assert(cl.eof);
    ck_assert_uint_eq(snapshot().replies[0x01], 1);
    ck_assert_int_eq(log_count("REJECT", "-", "01"), 1);
    ck_assert_int_eq(log_count("CONNECT", NULL, NULL), 0);
    ck_assert_int_eq(atomic_load(&echo_accepted), 0);
}
END_TEST

/* ---- suite --------------------------------------------------------------------- */

Suite *
suite(void) {
    Suite *s = suite_create("socks");

    TCase *tc = tcase_create("punta a punta");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_set_timeout(tc, 20);
    tcase_add_test(tc, test_tunnel_with_real_bnd);
    tcase_add_test(tc, test_fragmented_handshake);
    tcase_add_test(tc, test_pipelined_data_reaches_origin);
    tcase_add_test(tc, test_closed_port);
    tcase_add_test(tc, test_management_denied);
    tcase_add_test(tc, test_unresponsive_destination);
    tcase_add_test(tc, test_client_leaves_before_reply);
    tcase_add_test(tc, test_counts_add_up);
    tcase_add_test(tc, test_auth_tunnel);
    tcase_add_test(tc, test_auth_fragmented);
    tcase_add_test(tc, test_auth_rejected);
    tcase_add_test(tc, test_fqdn_goes_through_resolver);
    suite_add_tcase(s, tc);

    return s;
}

int
main(void) {
    // Un cliente que se va deja al proxy escribiendo en un socket cerrado.
    signal(SIGPIPE, SIG_IGN);
    SRunner *sr = srunner_create(suite());
    int number_failed;

    /* CK_ENV: igual que CK_NORMAL salvo que CK_VERBOSITY indique otra cosa */
    srunner_run_all(sr, CK_ENV);
    number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
