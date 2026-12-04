/**
 * resolver_test.c - pruebas de resolver.c con un selector real y sin red. Dueño: Tony.
 *
 * Como selector_test.c, incluye resolver.c: antes, cuatro macros cambian las funciones que
 * usa por las de juguete de este archivo. Así se controla, desde la prueba:
 *   - getaddrinfo/freeaddrinfo: listas propias, errores, y un hilo que se queda "dentro" de
 *     getaddrinfo hasta que la prueba lo suelta (gai_hold);
 *   - selector_notify_block: puede fallar con SELECTOR_ENOMEM las veces que se pida;
 *   - pthread_create: puede fallar en la llamada que se pida;
 *   - pthread_join/pthread_detach: se cuentan (qué hilos esperó resolver_destroy y cuáles
 *     soltó). Que un hilo ya no figure en /proc/self/task no lo prueba: después del join
 *     puede seguir listado un instante.
 * Las funciones de juguete corren en los hilos del pool: nunca verifican, solo anotan, y
 * cada cambio en `fk` se avisa con fk_cond (R-34). Las esperas son con condiciones; el plazo
 * solo detecta un cuelgue: si vence, la espera falla aunque la condición ya se cumpla.
 */
#include <arpa/inet.h>
#include <check.h>
#include <dirent.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "resolver.h"
#include "selector.h"
#include "tests.h"

int fake_getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                     struct addrinfo **res);
void fake_freeaddrinfo(struct addrinfo *res);
selector_status fake_notify_block(fd_selector s, int fd);
int fake_pthread_create(pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *),
                        void *arg);
int fake_pthread_join(pthread_t t, void **ret);
int fake_pthread_detach(pthread_t t);

#define getaddrinfo           fake_getaddrinfo
#define freeaddrinfo          fake_freeaddrinfo
#define selector_notify_block fake_notify_block
#define pthread_create        fake_pthread_create
#define pthread_join          fake_pthread_join
#define pthread_detach        fake_pthread_detach
#include "resolver.c"
#undef getaddrinfo
#undef freeaddrinfo
#undef selector_notify_block
#undef pthread_create
#undef pthread_join
#undef pthread_detach

#define WAIT_MS 5000    /* solo para detectar un cuelgue */

/* ---- funciones de juguete ------------------------------------------------------- */

static pthread_mutex_t fk_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  fk_cond  = PTHREAD_COND_INITIALIZER;

static struct {
    // getaddrinfo
    bool     hold;              // los hilos esperan dentro hasta que se suelte
    unsigned entered;           // llamadas que empezaron
    unsigned returned;          // llamadas que terminaron
    char     hosts[8][64];      // hosts recibidos, en orden
    char     service[16];       // el último
    struct addrinfo hints;      // las últimas
    bool     hints_null;
    bool     signals_blocked;   // todas las señales probadas, bloqueadas en el hilo
    // listas
    int      lists_alive;
    // selector_notify_block
    unsigned enomem_left;       // cuántas veces más responde SELECTOR_ENOMEM
    unsigned notify_calls;
    unsigned notify_delivered;
    // pthread_create
    unsigned create_calls;
    unsigned create_fail_at;    // 0: nunca
    unsigned joins;
    unsigned detaches;
    /*
     * Vigilancia del cierre, sin mirar el interior del pool (la prueba también compila
     * contra el stub). resolver_destroy() pone `stopping` con el mutex del pool y recién
     * después llama a pthread_join o pthread_detach: desde que se ve la primera de esas
     * llamadas, el cierre ya está marcado y ningún hilo debe avisar. Un aviso así se cuenta
     * y no llega al selector, que puede estar destruido. La prueba lo arma para un pool y lo
     * desarma antes de usar otro.
     */
    bool     armed;
    unsigned stop_mark;         // joins + detaches al armar
    unsigned notify_after_stop;
} fk;

static void
fk_reset(void) {
    pthread_mutex_lock(&fk_mutex);
    memset(&fk, 0, sizeof(fk));
    pthread_mutex_unlock(&fk_mutex);
}

/** nodo de una lista de juguete: el addrinfo y su dirección en un solo bloque */
struct fake_node {
    struct addrinfo         ai;
    struct sockaddr_storage ss;
};

static struct addrinfo *
fake_node(int family, const char *ip, uint16_t port) {
    struct fake_node *n = calloc(1, sizeof(*n));
    if(n == NULL) {
        return NULL;
    }
    n->ai.ai_family   = family;
    n->ai.ai_socktype = SOCK_STREAM;
    n->ai.ai_protocol = IPPROTO_TCP;
    n->ai.ai_addr     = (struct sockaddr *)&n->ss;
    if(family == AF_INET6) {
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)&n->ss;
        a->sin6_family = AF_INET6;
        a->sin6_port   = htons(port);
        inet_pton(AF_INET6, ip, &a->sin6_addr);
        n->ai.ai_addrlen = sizeof(*a);
    } else {
        struct sockaddr_in *a = (struct sockaddr_in *)&n->ss;
        a->sin_family = AF_INET;
        a->sin_port   = htons(port);
        inet_pton(AF_INET, ip, &a->sin_addr);
        n->ai.ai_addrlen = sizeof(*a);
    }
    return &n->ai;
}

static bool
all_signals_blocked(void) {
    sigset_t cur;
    pthread_sigmask(SIG_SETMASK, NULL, &cur);
    const int sigs[] = { SIGTERM, SIGINT, SIGALRM, SIGUSR1, SIGHUP, SIGPIPE };
    for(size_t i = 0; i < N(sigs); i++) {
        if(sigismember(&cur, sigs[i]) != 1) {
            return false;
        }
    }
    return true;
}

/**
 * "falla" -> EAI_NONAME. "doble" -> ::1 y después 127.0.0.1. Cualquier otro -> 127.0.0.1.
 */
int
fake_getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                 struct addrinfo **res) {
    const bool blocked = all_signals_blocked();
    pthread_mutex_lock(&fk_mutex);
    if(fk.entered < N(fk.hosts)) {
        snprintf(fk.hosts[fk.entered], sizeof(fk.hosts[0]), "%s", node);
    }
    snprintf(fk.service, sizeof(fk.service), "%s", service != NULL ? service : "(null)");
    fk.hints_null = hints == NULL;
    if(hints != NULL) {
        fk.hints = *hints;
    }
    fk.signals_blocked = (fk.entered == 0 || fk.signals_blocked) && blocked;
    fk.entered++;
    pthread_cond_broadcast(&fk_cond);
    while(fk.hold) {
        pthread_cond_wait(&fk_cond, &fk_mutex);
    }
    pthread_mutex_unlock(&fk_mutex);

    int ret = 0;
    *res = NULL;
    const uint16_t port = (uint16_t)atoi(service != NULL ? service : "0");
    if(strcmp(node, "falla") == 0) {
        ret = EAI_NONAME;
    } else if(strcmp(node, "doble") == 0) {
        *res = fake_node(AF_INET6, "::1", port);
        if(*res != NULL) {
            (*res)->ai_next = fake_node(AF_INET, "127.0.0.1", port);
        }
    } else {
        *res = fake_node(AF_INET, "127.0.0.1", port);
    }
    if(ret == 0 && *res == NULL) {
        ret = EAI_MEMORY;
    }

    pthread_mutex_lock(&fk_mutex);
    if(ret == 0) {
        fk.lists_alive++;
    }
    fk.returned++;
    pthread_cond_broadcast(&fk_cond);
    pthread_mutex_unlock(&fk_mutex);
    return ret;
}

void
fake_freeaddrinfo(struct addrinfo *res) {
    if(res == NULL) {
        return;
    }
    while(res != NULL) {
        struct addrinfo *next = res->ai_next;
        free(res);      // el addrinfo es el primer campo del nodo
        res = next;
    }
    pthread_mutex_lock(&fk_mutex);
    fk.lists_alive--;
    pthread_cond_broadcast(&fk_cond);
    pthread_mutex_unlock(&fk_mutex);
}

/** lo llama un hilo del pool, con el mutex del pool tomado */
selector_status
fake_notify_block(fd_selector s, int fd) {
    pthread_mutex_lock(&fk_mutex);
    fk.notify_calls++;
    pthread_cond_broadcast(&fk_cond);       // también cuando responde ENOMEM (R-34)
    if(fk.armed && fk.joins + fk.detaches > fk.stop_mark) {
        fk.notify_after_stop++;
        pthread_cond_broadcast(&fk_cond);
        pthread_mutex_unlock(&fk_mutex);
        return SELECTOR_SUCCESS;
    }
    const bool fail = fk.enomem_left > 0;
    if(fail) {
        fk.enomem_left--;
    }
    pthread_mutex_unlock(&fk_mutex);
    if(fail) {
        return SELECTOR_ENOMEM;
    }
    const selector_status st = selector_notify_block(s, fd);
    pthread_mutex_lock(&fk_mutex);
    fk.notify_delivered++;
    pthread_cond_broadcast(&fk_cond);
    pthread_mutex_unlock(&fk_mutex);
    return st;
}

int
fake_pthread_create(pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    pthread_mutex_lock(&fk_mutex);
    const unsigned call = ++fk.create_calls;
    const bool fail = fk.create_fail_at != 0 && call == fk.create_fail_at;
    pthread_cond_broadcast(&fk_cond);
    pthread_mutex_unlock(&fk_mutex);
    if(fail) {
        return EAGAIN;
    }
    return pthread_create(t, attr, fn, arg);
}

int
fake_pthread_join(pthread_t t, void **ret) {
    pthread_mutex_lock(&fk_mutex);
    fk.joins++;
    pthread_cond_broadcast(&fk_cond);
    pthread_mutex_unlock(&fk_mutex);
    return pthread_join(t, ret);
}

int
fake_pthread_detach(pthread_t t) {
    pthread_mutex_lock(&fk_mutex);
    fk.detaches++;
    pthread_cond_broadcast(&fk_cond);
    pthread_mutex_unlock(&fk_mutex);
    return pthread_detach(t);
}

/* ---- esperas -------------------------------------------------------------------- */

static int64_t
now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/**
 * Espera, con fk_mutex, a que `cond` (sobre `fk`) sea cierta, y lo verifica. Las funciones
 * de juguete avisan con fk_cond en cada cambio, así que la condición se ve apenas se cumple.
 * El plazo solo detecta un cuelgue: si vence, falla aunque la condición se cumpla al final,
 * porque eso significa que faltó un aviso y la prueba pasó por el plazo (R-34).
 */
#define ASSERT_FK(cond) do {                                                    \
        struct timespec dl_;                                                    \
        clock_gettime(CLOCK_REALTIME, &dl_);                                    \
        dl_.tv_sec += WAIT_MS / 1000;                                           \
        bool timedout_ = false;                                                 \
        pthread_mutex_lock(&fk_mutex);                                          \
        while(!(cond) && !timedout_) {                                          \
            timedout_ = pthread_cond_timedwait(&fk_cond, &fk_mutex, &dl_) == ETIMEDOUT; \
        }                                                                       \
        const bool ok_ = (cond);                                                \
        pthread_mutex_unlock(&fk_mutex);                                        \
        ck_assert_msg(!timedout_, "venció el plazo esperando: %s (%s)", #cond,  \
                      ok_ ? "se cumplió sin aviso" : "no se cumplió");          \
    } while(0)

static void
fk_release(void) {
    pthread_mutex_lock(&fk_mutex);
    fk.hold = false;
    pthread_cond_broadcast(&fk_cond);
    pthread_mutex_unlock(&fk_mutex);
}

static void
fk_hold(void) {
    pthread_mutex_lock(&fk_mutex);
    fk.hold = true;
    pthread_mutex_unlock(&fk_mutex);
}

static unsigned
fk_get(const unsigned *field) {
    pthread_mutex_lock(&fk_mutex);
    const unsigned v = *field;
    pthread_mutex_unlock(&fk_mutex);
    return v;
}

/** vigila el cierre del pool en uso (ver `armed`) */
static void
fk_arm(bool on) {
    pthread_mutex_lock(&fk_mutex);
    fk.armed     = on;
    fk.stop_mark = fk.joins + fk.detaches;
    pthread_mutex_unlock(&fk_mutex);
}

static int
fk_lists(void) {
    pthread_mutex_lock(&fk_mutex);
    const int v = fk.lists_alive;
    pthread_mutex_unlock(&fk_mutex);
    return v;
}

/** hilos del proceso */
static int
threads_now(void) {
    DIR *d = opendir("/proc/self/task");
    if(d == NULL) {
        return -1;
    }
    int n = 0;
    for(struct dirent *e = readdir(d); e != NULL; e = readdir(d)) {
        n += e->d_name[0] != '.';
    }
    closedir(d);
    return n;
}

/** espera a que el proceso tenga `n` hilos */
static bool
wait_threads(int n) {
    const int64_t end = now_ms() + WAIT_MS;
    while(threads_now() != n && now_ms() < end) {
        nanosleep(&(struct timespec) { .tv_sec = 0, .tv_nsec = 2 * 1000 * 1000 }, NULL);
    }
    return threads_now() == n;
}

/* ---- selector -------------------------------------------------------------------- */

#define NFDS 4

static fd_selector sel;
static bool        sel_lib;
static int         fds[NFDS][2];
static unsigned    events[NFDS];        /* eventos `block` recibidos por fd */
static int         base_threads;

static void
count_block(struct selector_key *key) {
    (*(unsigned *)key->data)++;
}

static const struct fd_handler block_handler = { .handle_block = count_block };

/** fds[i][0] es el "cliente" i: el aviso viaja por su número */
#define FD(i) (fds[(i)][0])

static fd_selector
new_selector(void) {
    fd_selector s = selector_new(64);
    if(s == NULL) {
        return NULL;
    }
    for(int i = 0; i < NFDS; i++) {
        if(selector_register(s, FD(i), &block_handler, OP_NOOP, &events[i]) != SELECTOR_SUCCESS) {
            selector_destroy(s);
            return NULL;
        }
    }
    return s;
}

/** corre el selector hasta que el fd `i` tenga `n` eventos */
static bool
wait_events(int i, unsigned n) {
    const int64_t end = now_ms() + WAIT_MS;
    while(events[i] < n && now_ms() < end) {
        if(selector_select(sel) != SELECTOR_SUCCESS) {
            return false;
        }
    }
    return events[i] >= n;
}

/** unas vueltas más del selector: para ver que no llega otro evento */
static void
spin(int rounds) {
    for(int k = 0; k < rounds; k++) {
        selector_select(sel);
    }
}

static void
release(void) {
    fk_release();
    resolver_destroy();
    if(sel != NULL) {
        selector_destroy(sel);
        sel = NULL;
    }
    if(sel_lib) {
        selector_close();
        sel_lib = false;
    }
    for(int i = 0; i < NFDS; i++) {
        for(int k = 0; k < 2; k++) {
            if(fds[i][k] != -1) {
                close(fds[i][k]);
                fds[i][k] = -1;
            }
        }
    }
}

#define SETUP_CHECK(cond, msg) do {                 \
        if(!(cond)) {                               \
            release();                              \
            ck_abort_msg("setup: %s", (msg));       \
        }                                           \
    } while(0)

static void
setup(void) {
    fk_reset();
    sel = NULL;
    sel_lib = false;
    memset(events, 0, sizeof(events));
    for(int i = 0; i < NFDS; i++) {
        fds[i][0] = fds[i][1] = -1;
    }
    base_threads = threads_now();
    SETUP_CHECK(base_threads > 0, "no se pueden contar los hilos (/proc/self/task)");
    const struct selector_init conf = {
        .signal         = SIGALRM,
        .select_timeout = { .tv_sec = 0, .tv_nsec = 20 * 1000 * 1000 },
    };
    sel_lib = selector_init(&conf) == SELECTOR_SUCCESS;
    SETUP_CHECK(sel_lib, "selector_init");
    for(int i = 0; i < NFDS; i++) {
        SETUP_CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds[i]) == 0, "socketpair");
    }
    sel = new_selector();
    SETUP_CHECK(sel != NULL, "selector");
}

static void
teardown(void) {
    release();
}

/** retira el job y verifica que no quede nada: lista liberada */
static void
take_and_free(struct resolver_job **job, int expected_error) {
    struct addrinfo *res = NULL;
    ck_assert_int_eq(resolver_take(job, &res), expected_error);
    ck_assert_ptr_null(*job);
    if(expected_error == 0) {
        ck_assert_ptr_nonnull(res);
    } else {
        ck_assert_ptr_null(res);
    }
    fake_freeaddrinfo(res);
}

/* ---- pruebas -------------------------------------------------------------------- */

/** sin pool: RESOLVER_ERROR, *job en NULL y nadie resuelve */
START_TEST(test_submit_without_pool) {
    struct resolver_job *job = (struct resolver_job *)1;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "x", 80, &job), RESOLVER_ERROR);
    ck_assert_ptr_null(job);
    spin(3);
    ck_assert_uint_eq(events[0], 0);
    ck_assert_uint_eq(fk_get(&fk.entered), 0);
}
END_TEST

/**
 * Un pedido: getaddrinfo con las opciones acordadas (AF_UNSPEC, SOCK_STREAM, IPPROTO_TCP,
 * solo AI_NUMERICSERV, puerto en decimal), un único evento en el fd del pedido y la lista
 * en el orden recibido.
 */
START_TEST(test_resolves_once) {
    ck_assert(resolver_init(1, 4));
    struct resolver_job *job = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(1), "doble", 8080, &job), RESOLVER_OK);
    ck_assert_ptr_nonnull(job);

    ck_assert(wait_events(1, 1));
    struct addrinfo *res = NULL;
    ck_assert_int_eq(resolver_take(&job, &res), 0);
    ck_assert_ptr_null(job);
    ck_assert_ptr_nonnull(res);
    ck_assert_int_eq(res->ai_family, AF_INET6);
    ck_assert_uint_eq(ntohs(((struct sockaddr_in6 *)res->ai_addr)->sin6_port), 8080);
    ck_assert_ptr_nonnull(res->ai_next);
    ck_assert_int_eq(res->ai_next->ai_family, AF_INET);
    fake_freeaddrinfo(res);

    pthread_mutex_lock(&fk_mutex);
    const bool hints_null = fk.hints_null;
    const struct addrinfo hints = fk.hints;
    char service[16];
    memcpy(service, fk.service, sizeof(service));
    pthread_mutex_unlock(&fk_mutex);
    ck_assert(!hints_null);
    ck_assert_int_eq(hints.ai_family, AF_UNSPEC);
    ck_assert_int_eq(hints.ai_socktype, SOCK_STREAM);
    ck_assert_int_eq(hints.ai_protocol, IPPROTO_TCP);
    ck_assert_int_eq(hints.ai_flags, AI_NUMERICSERV);
    ck_assert_str_eq(service, "8080");

    spin(5);
    ck_assert_uint_eq(events[1], 1);
    ck_assert_uint_eq(events[0] + events[2] + events[3], 0);
    ck_assert_int_eq(fk_lists(), 0);
}
END_TEST

/** el puerto va en decimal también en los extremos */
START_TEST(test_port_limits) {
    ck_assert(resolver_init(1, 4));
    const uint16_t ports[] = { 0, 1, 65535 };
    const char *expected[] = { "0", "1", "65535" };
    for(size_t k = 0; k < N(ports); k++) {
        struct resolver_job *job = NULL;
        ck_assert_int_eq(resolver_submit(sel, FD(0), "h", ports[k], &job), RESOLVER_OK);
        ck_assert(wait_events(0, (unsigned)k + 1));
        take_and_free(&job, 0);
        pthread_mutex_lock(&fk_mutex);
        char service[16];
        memcpy(service, fk.service, sizeof(service));
        pthread_mutex_unlock(&fk_mutex);
        ck_assert_str_eq(service, expected[k]);
    }
}
END_TEST

/** un error de getaddrinfo llega como código EAI_*, sin lista */
START_TEST(test_error_code) {
    ck_assert(resolver_init(1, 4));
    struct resolver_job *job = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "falla", 80, &job), RESOLVER_OK);
    ck_assert(wait_events(0, 1));
    take_and_free(&job, EAI_NONAME);
    spin(3);
    ck_assert_uint_eq(events[0], 1);
}
END_TEST

/** el host se copia: cambiar el buffer de quien llama no cambia lo que se resuelve */
START_TEST(test_host_is_copied) {
    ck_assert(resolver_init(1, 4));
    fk_hold();
    struct resolver_job *first = NULL, *job = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "primero", 80, &first), RESOLVER_OK);
    ASSERT_FK(fk.entered == 1);        // el único hilo está ocupado
    char host[] = "example.org";
    ck_assert_int_eq(resolver_submit(sel, FD(1), host, 80, &job), RESOLVER_OK);
    memset(host, 'X', sizeof(host) - 1);
    fk_release();

    ck_assert(wait_events(0, 1));
    ck_assert(wait_events(1, 1));
    take_and_free(&first, 0);
    take_and_free(&job, 0);
    pthread_mutex_lock(&fk_mutex);
    char seen[64];
    memcpy(seen, fk.hosts[1], sizeof(seen));
    pthread_mutex_unlock(&fk_mutex);
    ck_assert_str_eq(seen, "example.org");
}
END_TEST

/** queue_max cuenta los que esperan: con el hilo ocupado entran 2, el tercero no */
START_TEST(test_queue_full) {
    ck_assert(resolver_init(1, 2));
    fk_hold();
    struct resolver_job *a = NULL, *b = NULL, *c = NULL, *d = (struct resolver_job *)1;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &a), RESOLVER_OK);
    ASSERT_FK(fk.entered == 1);
    ck_assert_int_eq(resolver_submit(sel, FD(1), "b", 80, &b), RESOLVER_OK);
    ck_assert_int_eq(resolver_submit(sel, FD(2), "c", 80, &c), RESOLVER_OK);
    ck_assert_int_eq(resolver_submit(sel, FD(3), "d", 80, &d), RESOLVER_FULL);
    ck_assert_ptr_null(d);
    fk_release();

    ck_assert(wait_events(0, 1) && wait_events(1, 1) && wait_events(2, 1));
    take_and_free(&a, 0);
    take_and_free(&b, 0);
    take_and_free(&c, 0);
    spin(3);
    ck_assert_uint_eq(events[3], 0);
    ck_assert_uint_eq(fk_get(&fk.entered), 3);
    ck_assert_int_eq(fk_lists(), 0);
}
END_TEST

/** cancelar uno que espera: true, *job en NULL, nunca se resuelve ni avisa */
START_TEST(test_cancel_queued) {
    ck_assert(resolver_init(1, 4));
    fk_hold();
    struct resolver_job *a = NULL, *b = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &a), RESOLVER_OK);
    ASSERT_FK(fk.entered == 1);
    ck_assert_int_eq(resolver_submit(sel, FD(1), "b", 80, &b), RESOLVER_OK);
    ck_assert(resolver_cancel(&b));
    ck_assert_ptr_null(b);
    fk_release();

    ck_assert(wait_events(0, 1));
    take_and_free(&a, 0);
    spin(5);
    ck_assert_uint_eq(events[1], 0);
    ck_assert_uint_eq(fk_get(&fk.entered), 1);
}
END_TEST

/** cancelar uno en vuelo: false, *job sigue válido, y el evento llega igual */
START_TEST(test_cancel_running) {
    ck_assert(resolver_init(1, 4));
    fk_hold();
    struct resolver_job *a = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &a), RESOLVER_OK);
    ASSERT_FK(fk.entered == 1);
    ck_assert(!resolver_cancel(&a));
    ck_assert_ptr_nonnull(a);
    fk_release();

    ck_assert(wait_events(0, 1));
    take_and_free(&a, 0);
}
END_TEST

/** cancelar uno que ya terminó: false, y se retira con take */
START_TEST(test_cancel_done) {
    ck_assert(resolver_init(1, 4));
    struct resolver_job *a = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &a), RESOLVER_OK);
    ck_assert(wait_events(0, 1));
    ck_assert(!resolver_cancel(&a));
    ck_assert_ptr_nonnull(a);
    take_and_free(&a, 0);
}
END_TEST

/** SELECTOR_ENOMEM tres veces: se reintenta y llega un solo aviso */
START_TEST(test_notify_enomem_retries) {
    ck_assert(resolver_init(1, 4));
    pthread_mutex_lock(&fk_mutex);
    fk.enomem_left = 3;
    pthread_mutex_unlock(&fk_mutex);
    struct resolver_job *a = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &a), RESOLVER_OK);

    ck_assert(wait_events(0, 1));
    take_and_free(&a, 0);
    spin(5);
    ck_assert_uint_eq(events[0], 1);
    ck_assert_uint_eq(fk_get(&fk.notify_calls), 4);
    ck_assert_uint_eq(fk_get(&fk.notify_delivered), 1);
}
END_TEST

/**
 * destroy mientras un hilo reintenta el aviso (SELECTOR_ENOMEM sin fin): al retomar el
 * mutex, el hilo ve el cierre y no vuelve a tocar el selector; destroy lo espera (estaba
 * fuera de getaddrinfo) y libera el job publicado con su lista.
 */
START_TEST(test_destroy_during_notify_retry) {
    ck_assert(resolver_init(1, 4));
    fk_arm(true);
    pthread_mutex_lock(&fk_mutex);
    fk.enomem_left = (unsigned)-1;
    pthread_mutex_unlock(&fk_mutex);
    struct resolver_job *a = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &a), RESOLVER_OK);
    ASSERT_FK(fk.notify_calls >= 3);            // está reintentando

    resolver_destroy();
    ck_assert_uint_eq(fk_get(&fk.joins), 1);
    ck_assert_uint_eq(fk_get(&fk.detaches), 0);
    ck_assert(wait_threads(base_threads));
    fk_arm(false);
    ck_assert_uint_eq(fk_get(&fk.notify_after_stop), 0);
    ck_assert_uint_eq(fk_get(&fk.notify_delivered), 0);
    ck_assert_int_eq(fk_lists(), 0);
    spin(3);
    ck_assert_uint_eq(events[0], 0);
}
END_TEST

/** el pool usa `workers` hilos; destroy espera (join) a los ociosos y no suelta ninguno */
START_TEST(test_workers_and_destroy_joins_idle) {
    ck_assert(resolver_init(3, 4));
    ck_assert(wait_threads(base_threads + 3));
    resolver_destroy();
    ck_assert_uint_eq(fk_get(&fk.joins), 3);
    ck_assert_uint_eq(fk_get(&fk.detaches), 0);
    ck_assert(wait_threads(base_threads));
    ck_assert(resolver_init(1, 4));
    ck_assert(wait_threads(base_threads + 1));
}
END_TEST

/** dos init seguidos: el segundo falla y no crea hilos; con 0 hilos, tampoco */
START_TEST(test_init_twice_fails) {
    ck_assert(resolver_init(1, 4));
    ck_assert(wait_threads(base_threads + 1));
    ck_assert(!resolver_init(2, 4));
    ck_assert_int_eq(threads_now(), base_threads + 1);
    resolver_destroy();
    ck_assert(!resolver_init(0, 4));            // sin hilos no hay pool
    ck_assert_uint_eq(fk_get(&fk.create_calls), 1);
    ck_assert(wait_threads(base_threads));
}
END_TEST

/**
 * Los hilos tienen todas las señales bloqueadas (SIGTERM, SIGINT y la del selector son
 * del principal), y la máscara del principal queda como estaba.
 */
START_TEST(test_signals_blocked_in_workers) {
    sigset_t before, after;
    pthread_sigmask(SIG_SETMASK, NULL, &before);
    ck_assert(resolver_init(2, 4));
    pthread_sigmask(SIG_SETMASK, NULL, &after);
    for(int sig = 1; sig < SIGRTMIN; sig++) {
        ck_assert_msg(sigismember(&before, sig) == sigismember(&after, sig),
                      "la máscara del principal cambió en la señal %d", sig);
    }
    ck_assert(!all_signals_blocked());      // el principal no quedó con todo bloqueado

    struct resolver_job *a = NULL, *b = NULL;
    fk_hold();
    ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &a), RESOLVER_OK);
    ck_assert_int_eq(resolver_submit(sel, FD(1), "b", 80, &b), RESOLVER_OK);
    ASSERT_FK(fk.entered == 2);        // los dos hilos
    fk_release();
    ck_assert(wait_events(0, 1) && wait_events(1, 1));
    take_and_free(&a, 0);
    take_and_free(&b, 0);
    pthread_mutex_lock(&fk_mutex);
    const bool blocked = fk.signals_blocked;
    pthread_mutex_unlock(&fk_mutex);
    ck_assert(blocked);
}
END_TEST

/**
 * Falla la tercera creación de 4: init da false, no queda ningún hilo, la máscara del
 * principal se restaura y después se puede iniciar otro pool.
 */
START_TEST(test_partial_create_failure) {
    sigset_t before, after;
    pthread_sigmask(SIG_SETMASK, NULL, &before);
    pthread_mutex_lock(&fk_mutex);
    fk.create_fail_at = 3;
    pthread_mutex_unlock(&fk_mutex);

    ck_assert(!resolver_init(4, 4));
    ck_assert_uint_eq(fk_get(&fk.create_calls), 3);
    ck_assert_uint_eq(fk_get(&fk.joins), 2);         // los 2 creados, esperados
    ck_assert_uint_eq(fk_get(&fk.detaches), 0);
    ck_assert(wait_threads(base_threads));
    pthread_sigmask(SIG_SETMASK, NULL, &after);
    for(int sig = 1; sig < SIGRTMIN; sig++) {
        ck_assert_msg(sigismember(&before, sig) == sigismember(&after, sig),
                      "la máscara del principal cambió en la señal %d", sig);
    }
    struct resolver_job *job = (struct resolver_job *)1;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &job), RESOLVER_ERROR);
    ck_assert_ptr_null(job);

    pthread_mutex_lock(&fk_mutex);
    fk.create_fail_at = 0;
    pthread_mutex_unlock(&fk_mutex);
    ck_assert(resolver_init(2, 4));
    ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &job), RESOLVER_OK);
    ck_assert(wait_events(0, 1));
    take_and_free(&job, 0);
}
END_TEST

/**
 * destroy libera lo que no es de ningún hilo: un job terminado que nadie retiró (con su
 * lista) y uno en la cola. El que está en getaddrinfo es de su hilo: destroy lo suelta y,
 * cuando vuelve, el hilo libera la lista sin avisar.
 */
START_TEST(test_destroy_frees_pending) {
    ck_assert(resolver_init(1, 4));
    struct resolver_job *done = NULL, *a = NULL, *queued = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "terminado", 80, &done), RESOLVER_OK);
    ck_assert(wait_events(0, 1));               // terminado y avisado; no se retira
    fk_hold();
    ck_assert_int_eq(resolver_submit(sel, FD(1), "a", 80, &a), RESOLVER_OK);
    ASSERT_FK(fk.entered == 2);
    ck_assert_int_eq(resolver_submit(sel, FD(2), "en cola", 80, &queued), RESOLVER_OK);
    ck_assert_int_eq(fk_lists(), 1);

    resolver_destroy();                         // los tres jobs dejan de ser válidos
    ck_assert_int_eq(fk_lists(), 0);            // la del terminado, liberada
    ck_assert_uint_eq(fk_get(&fk.joins), 0);
    ck_assert_uint_eq(fk_get(&fk.detaches), 1);
    fk_release();
    ASSERT_FK(fk.returned == 2 && fk.lists_alive == 0);
    ck_assert(wait_threads(base_threads));
    ck_assert_uint_eq(fk_get(&fk.entered), 2);  // el de la cola nunca se resolvió
    ck_assert_uint_eq(fk_get(&fk.notify_calls), 1);
    spin(3);
    ck_assert_uint_eq(events[1], 0);
    ck_assert_uint_eq(events[2], 0);
}
END_TEST

/**
 * Cruce del cierre: un hilo queda dentro de getaddrinfo; destroy lo suelta; se destruye el
 * selector viejo y se arranca otro pool con otro selector; recién entonces vuelve el hilo.
 * Tiene que liberar su lista con el pool viejo, sin avisar a nadie, y terminar. El pool
 * nuevo funciona en todo momento.
 */
START_TEST(test_destroy_crossing) {
    ck_assert(resolver_init(1, 4));
    fk_arm(true);
    fk_hold();
    struct resolver_job *a = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(0), "lento", 80, &a), RESOLVER_OK);
    ASSERT_FK(fk.entered == 1);

    resolver_destroy();                         // el hilo ocupado queda suelto
    ck_assert_uint_eq(fk_get(&fk.joins), 0);
    ck_assert_uint_eq(fk_get(&fk.detaches), 1);
    ck_assert_int_eq(threads_now(), base_threads + 1);   // sigue dentro de getaddrinfo
    selector_destroy(sel);
    sel = new_selector();
    ck_assert_ptr_nonnull(sel);
    ck_assert(resolver_init(1, 4));
    ck_assert(wait_threads(base_threads + 2));

    fk_release();                               // vuelve el hilo viejo
    ASSERT_FK(fk.returned == 1 && fk.lists_alive == 0);
    ck_assert(wait_threads(base_threads + 1));  // terminó; queda el del pool nuevo
    fk_arm(false);                              // el pool nuevo avisa normalmente
    ck_assert_uint_eq(fk_get(&fk.notify_calls), 0);   // ni siquiera intentó avisar

    struct resolver_job *b = NULL;
    ck_assert_int_eq(resolver_submit(sel, FD(1), "b", 80, &b), RESOLVER_OK);
    ck_assert(wait_events(1, 1));
    take_and_free(&b, 0);
    spin(3);
    ck_assert_uint_eq(events[0], 0);
    ck_assert_uint_eq(fk_get(&fk.notify_calls), 1);
}
END_TEST

/** iniciar y detener varias veces, resolviendo cada vez */
START_TEST(test_reinit) {
    for(unsigned k = 0; k < 3; k++) {
        ck_assert(resolver_init(2, 4));
        struct resolver_job *job = NULL;
        ck_assert_int_eq(resolver_submit(sel, FD(0), "a", 80, &job), RESOLVER_OK);
        ck_assert(wait_events(0, k + 1));
        take_and_free(&job, 0);
        resolver_destroy();
        ck_assert_uint_eq(fk_get(&fk.joins), 2 * (k + 1));
        ck_assert(wait_threads(base_threads));
    }
    ck_assert_uint_eq(fk_get(&fk.detaches), 0);
    ck_assert_int_eq(fk_lists(), 0);
}
END_TEST

/* ---- suite ---------------------------------------------------------------------- */

static Suite *
suite(void) {
    Suite *s = suite_create("resolver");
    TCase *tc = tcase_create("pool");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_set_timeout(tc, 20);
    tcase_add_test(tc, test_submit_without_pool);
    tcase_add_test(tc, test_resolves_once);
    tcase_add_test(tc, test_port_limits);
    tcase_add_test(tc, test_error_code);
    tcase_add_test(tc, test_host_is_copied);
    tcase_add_test(tc, test_queue_full);
    tcase_add_test(tc, test_cancel_queued);
    tcase_add_test(tc, test_cancel_running);
    tcase_add_test(tc, test_cancel_done);
    tcase_add_test(tc, test_notify_enomem_retries);
    tcase_add_test(tc, test_destroy_during_notify_retry);
    tcase_add_test(tc, test_workers_and_destroy_joins_idle);
    tcase_add_test(tc, test_init_twice_fails);
    tcase_add_test(tc, test_signals_blocked_in_workers);
    tcase_add_test(tc, test_partial_create_failure);
    tcase_add_test(tc, test_destroy_frees_pending);
    tcase_add_test(tc, test_destroy_crossing);
    tcase_add_test(tc, test_reinit);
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
