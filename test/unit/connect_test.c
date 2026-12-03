#include <arpa/inet.h>
#include <check.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "clock.h"
#include "config.h"
#include "conn.h"
#include "connect.h"
#include "handshake.h"
#include "policy.h"
#include "tests.h"

/*
 * Pruebas de connect.c con sockets reales por loopback.
 *
 * El reloj también es de juguete (clock_now_ms): los plazos se verifican exactos y el paso
 * del tiempo se simula sin esperar.
 *
 * conn.c y handshake.c son de juguete: se definen acá conn_attach_origin,
 * conn_detach_origin, conn_set_deadline, handshake_succeed y handshake_fail (como hace
 * conn_test.c con handshake.h y connect.h, contratos.md §11). Así el enlazador no toma
 * conn.o ni handshake.o de libserver.a, y cada llamada queda registrada. El selector no
 * interviene: la prueba espera el evento con poll() y llama a connect_ready() como lo haría
 * conn.c. El camino completo, con conn.c real, lo prueba el paso 3c.
 */

/* ---- reloj de juguete ---------------------------------------------------------- */

static int64_t fake_now;
/** cuánto avanza el reloj después de cada lectura */
static int64_t fake_step;

int64_t
clock_now_ms(void) {
    const int64_t t = fake_now;
    fake_now += fake_step;
    return t;
}

/* ---- conn.c y handshake.c de juguete ------------------------------------------ */

static struct {
    int              attach, detach, deadline, succeed, fail;
    bool             attach_ok;         /* qué responde conn_attach_origin */
    bool             nonblocking;       /* el fd llegó con O_NONBLOCK */
    int64_t          deadline_ms;       /* último plazo pedido */
    enum socks_reply fail_code;
    bool             succeed_connected; /* getpeername del origen funcionaba (D8 del 3a) */
} fk;

bool
conn_attach_origin(struct conn *c, int fd) {
    fk.attach++;
    fk.nonblocking = (fcntl(fd, F_GETFL) & O_NONBLOCK) != 0;
    if(!fk.attach_ok || c->origin_fd != -1) {
        close(fd);                      /* como conn.c: si falla, lo cierra */
        return false;
    }
    c->origin_fd = fd;
    return true;
}

void
conn_detach_origin(struct conn *c) {
    fk.detach++;
    if(c->origin_fd != -1) {
        close(c->origin_fd);
        c->origin_fd = -1;
    }
}

void
conn_set_deadline(struct conn *c, int64_t ms) {
    (void)c;
    fk.deadline++;
    fk.deadline_ms = ms;
}

unsigned
handshake_succeed(struct conn *c) {
    fk.succeed++;
    struct sockaddr_storage peer;
    socklen_t len = sizeof(peer);
    fk.succeed_connected = c->origin_fd != -1
                           && getpeername(c->origin_fd, (struct sockaddr *)&peer, &len) == 0;
    return CONN_REPLY_WRITE;
}

unsigned
handshake_fail(struct conn *c, enum socks_reply code) {
    (void)c;
    fk.fail++;
    fk.fail_code = code;
    return CONN_REPLY_WRITE;
}

/* ---- entorno ------------------------------------------------------------------ */

static void
setup(void) {
    const struct socks5args args = { .disectors_enabled = false };
    config_init(&args, 500);
    policy_set_management(NULL);
    memset(&fk, 0, sizeof(fk));
    fk.attach_ok = true;
    fake_now  = 1000000;
    fake_step = 0;
}

static void
teardown(void) {
    policy_set_management(NULL);
}

static struct conn *
new_conn(void) {
    struct conn *c = calloc(1, sizeof(*c));
    ck_assert_ptr_nonnull(c);
    c->client_fd = -1;
    c->origin_fd = -1;
    connect_ctx_init(&c->connect);
    return c;
}

static void
free_conn(struct conn *c) {
    if(c->origin_fd != -1) {
        close(c->origin_fd);
    }
    connect_ctx_destroy(&c->connect);
    free(c);
}

static struct sockaddr_in
loopback(uint16_t port) {
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return a;
}

/** socket pasivo en 127.0.0.1 con puerto efímero; deja su dirección en `out` */
static int
listener(int backlog, struct sockaddr_in *out) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_ne(fd, -1);
    *out = loopback(0);
    ck_assert_int_eq(bind(fd, (struct sockaddr *)out, sizeof(*out)), 0);
    ck_assert_int_eq(listen(fd, backlog), 0);
    socklen_t len = sizeof(*out);
    ck_assert_int_eq(getsockname(fd, (struct sockaddr *)out, &len), 0);
    return fd;
}

/** un puerto de 127.0.0.1 en el que no escucha nadie */
static struct sockaddr_in
closed_port(void) {
    struct sockaddr_in a;
    close(listener(1, &a));
    return a;
}

/** el número de fd más bajo libre: sirve para ver que no quedan descriptores abiertos */
static int
lowest_free_fd(void) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_ne(fd, -1);
    close(fd);
    return fd;
}

/**
 * Origen armado a mano, como lo deja connect_start: socket no bloqueante con connect() en
 * curso. Así connect_ready y connect_timeout se prueban solos, aunque connect_start falle.
 */
static void
pending_origin(struct conn *c, const struct sockaddr_in *a) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_ne(fd, -1);
    ck_assert_int_ne(fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK), -1);
    const int r = connect(fd, (const struct sockaddr *)a, sizeof(*a));
    ck_assert(r == 0 || errno == EINPROGRESS);
    c->origin_fd = fd;
    c->connect.total_deadline   = fake_now + 20000;
    c->connect.attempt_deadline = fake_now + 5000;
}

static void
wait_writable(int fd) {
    struct pollfd p = { .fd = fd, .events = POLLOUT };
    ck_assert_int_eq(poll(&p, 1, 3000), 1);
}

/**
 * Candidata armada a mano, para controlar por qué camino falla cada una. Como la lista no
 * es de getaddrinfo no se entrega con connect_ctx_set_resolved (la liberaría con
 * freeaddrinfo): la prueba apunta `next` a la primera.
 */
static void
candidate(struct addrinfo *ai, struct sockaddr_in *sa, const struct sockaddr_in *a,
          struct addrinfo *next) {
    *sa = *a;
    *ai = (struct addrinfo) {
        .ai_family   = AF_INET,
        .ai_socktype = SOCK_STREAM,
        .ai_protocol = IPPROTO_TCP,
        .ai_addrlen  = sizeof(*sa),
        .ai_addr     = (struct sockaddr *)sa,
        .ai_next     = next,
    };
}

static void
set_literal(struct conn *c, const struct sockaddr_in *a) {
    connect_ctx_set_literal(&c->connect, (const struct sockaddr *)a, sizeof(*a));
}

/** como conn.c: espera escritura en el origen y llama a connect_ready, hasta salir de
 *  CONN_CONNECTING */
static unsigned
drive(struct conn *c, unsigned st) {
    for(int i = 0; i < 10 && st == CONN_CONNECTING; i++) {
        struct pollfd p = { .fd = c->origin_fd, .events = POLLOUT };
        ck_assert_int_eq(poll(&p, 1, 3000), 1);
        st = connect_ready(c);
    }
    return st;
}

#define ASSERT_ORIGIN(c, a) do {                                                   \
        ck_assert_int_eq((c)->origin_addr.ss_family, AF_INET);                     \
        ck_assert_mem_eq(&(c)->origin_addr, (a), sizeof(struct sockaddr_in));      \
    } while(0)

/* ---- candidata única ---------------------------------------------------------- */

/* la IP pedida por el cliente es la única candidata, sin lista de getaddrinfo */
START_TEST(test_set_literal) {
    struct conn *c = new_conn();
    const struct sockaddr_in a = loopback(8080);

    set_literal(c, &a);
    ck_assert_ptr_eq(c->connect.next, &c->connect.literal);
    ck_assert_ptr_null(c->connect.literal.ai_next);
    ck_assert_ptr_null(c->connect.resolved);
    ck_assert_int_eq(c->connect.literal.ai_family, AF_INET);
    ck_assert_int_eq(c->connect.literal.ai_socktype, SOCK_STREAM);
    ck_assert_uint_eq(c->connect.literal.ai_addrlen, sizeof(a));
    ck_assert_mem_eq(c->connect.literal.ai_addr, &a, sizeof(a));

    /* una longitud imposible no copia nada: no hay candidata */
    connect_ctx_set_literal(&c->connect, (const struct sockaddr *)&a,
                            sizeof(struct sockaddr_storage) + 1);
    ck_assert_ptr_null(c->connect.next);
    free_conn(c);
}
END_TEST

/* el intento: socket no bloqueante entregado a conn.c, plazo del intento y del total */
START_TEST(test_start_attaches_nonblocking_socket) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(4, &a);
    set_literal(c, &a);

    const int64_t t0 = fake_now;
    const unsigned st = connect_start(c);
    ck_assert_int_eq(fk.attach, 1);
    ck_assert(fk.nonblocking);
    ck_assert_int_ne(c->origin_fd, -1);
    ck_assert_uint_eq(st, CONN_CONNECTING);
    ASSERT_ORIGIN(c, &a);
    /* 5 s por intento y 20 s en total (decisión 13): manda el del intento */
    ck_assert_int_eq(fk.deadline, 1);
    ck_assert_int_eq(fk.deadline_ms, 5000);
    ck_assert_int_eq(c->connect.total_deadline, t0 + 20000);
    ck_assert_int_eq(c->connect.attempt_deadline, t0 + 5000);
    /* no se espera en el acto, aunque connect() haya terminado */
    ck_assert_int_eq(fk.succeed + fk.fail, 0);
    free_conn(c);
    close(l);
}
END_TEST

/* conectó: handshake_succeed, con el socket ya conectado (precondición D8 del 3a) */
START_TEST(test_ready_succeeds_when_connected) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(4, &a);
    pending_origin(c, &a);
    wait_writable(c->origin_fd);

    ck_assert_uint_eq(connect_ready(c), CONN_REPLY_WRITE);
    ck_assert_int_eq(fk.succeed, 1);
    ck_assert(fk.succeed_connected);
    ck_assert_int_eq(fk.fail, 0);
    ck_assert_int_eq(fk.detach, 0);
    ck_assert_int_ne(c->origin_fd, -1);
    free_conn(c);
    close(l);
}
END_TEST

/*
 * Evento viejo (contratos.md §5): connect() sigue en curso, SO_ERROR vale 0 y getpeername
 * da ENOTCONN. Se sigue esperando, sin responder. La cola llena del socket pasivo deja el
 * SYN sin respuesta.
 */
START_TEST(test_ready_in_progress_keeps_waiting) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(0, &a);
    const int first = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_eq(connect(first, (struct sockaddr *)&a, sizeof(a)), 0);  /* llena la cola */
    pending_origin(c, &a);

    ck_assert_uint_eq(connect_ready(c), CONN_CONNECTING);
    ck_assert_int_eq(fk.succeed + fk.fail, 0);
    ck_assert_int_eq(fk.detach, 0);
    ck_assert_int_ne(c->origin_fd, -1);
    free_conn(c);
    close(first);
    close(l);
}
END_TEST

/* venció el plazo del intento y no hay otra candidata: 0x06 (decisión 14) */
START_TEST(test_timeout_replies_ttl_expired) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(0, &a);
    const int first = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_eq(connect(first, (struct sockaddr *)&a, sizeof(a)), 0);
    pending_origin(c, &a);

    ck_assert_uint_eq(connect_timeout(c), CONN_REPLY_WRITE);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_TTL_EXPIRED);
    ck_assert_int_eq(fk.detach, 1);
    ck_assert_int_eq(c->origin_fd, -1);
    ck_assert_int_eq(fk.succeed, 0);
    free_conn(c);
    close(first);
    close(l);
}
END_TEST

/* puerto cerrado: el rechazo llega por SO_ERROR; 0x05, y el socket se descarta */
START_TEST(test_ready_refused) {
    struct conn *c = new_conn();
    const struct sockaddr_in a = closed_port();
    pending_origin(c, &a);
    wait_writable(c->origin_fd);

    ck_assert_uint_eq(connect_ready(c), CONN_REPLY_WRITE);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_CONNECTION_REFUSED);
    ck_assert_int_eq(fk.detach, 1);
    ck_assert_int_eq(c->origin_fd, -1);
    ck_assert_int_eq(fk.succeed, 0);
    free_conn(c);
}
END_TEST

/* de punta a punta en connect.c: connect_start y después connect_ready, como conn.c */
START_TEST(test_start_then_refused) {
    struct conn *c = new_conn();
    const struct sockaddr_in a = closed_port();
    set_literal(c, &a);

    const unsigned st = drive(c, connect_start(c));
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_CONNECTION_REFUSED);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    ck_assert_int_eq(c->origin_fd, -1);
    ck_assert_int_eq(fk.detach, fk.attach);
    ck_assert_int_eq(fk.succeed, 0);
    ASSERT_ORIGIN(c, &a);
    free_conn(c);
}
END_TEST

/*
 * connect() falla en el acto (una longitud de dirección inválida da EINVAL): se responde
 * por errno, sin entregar el fd, y el fd se cierra.
 */
START_TEST(test_immediate_failure_closes_socket) {
    struct conn *c = new_conn();
    const struct sockaddr_in a = loopback(80);
    connect_ctx_set_literal(&c->connect, (const struct sockaddr *)&a, sizeof(a) - 1);
    const int free_before = lowest_free_fd();

    const unsigned st = connect_start(c);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_GENERAL_FAILURE);
    ck_assert_int_eq(fk.attach, 0);
    ck_assert_int_eq(lowest_free_fd(), free_before);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    free_conn(c);
}
END_TEST

/* destino prohibido (decisión 15): 0x02 sin abrir un socket; el registro lleva la IP */
START_TEST(test_policy_denies_management) {
    const struct sockaddr_in mng = loopback(1);  /* puerto 1: nunca es efímero */
    policy_set_management((const struct sockaddr *)&mng);
    struct conn *c = new_conn();
    set_literal(c, &mng);
    const int free_before = lowest_free_fd();

    const unsigned st = connect_start(c);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_NOT_ALLOWED);
    ck_assert_int_eq(fk.attach, 0);
    ck_assert_int_eq(lowest_free_fd(), free_before);
    ASSERT_ORIGIN(c, &mng);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    free_conn(c);
}
END_TEST

/* una familia que no es IP: 0x08, sin abrir un socket */
START_TEST(test_unsupported_family) {
    struct conn *c = new_conn();
    struct sockaddr_un un = { .sun_family = AF_UNIX };
    strcpy(un.sun_path, "/tmp/no-es-ip");
    connect_ctx_set_literal(&c->connect, (const struct sockaddr *)&un, sizeof(un));

    const unsigned st = connect_start(c);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_ATYP_NOT_SUPPORTED);
    ck_assert_int_eq(fk.attach, 0);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    free_conn(c);
}
END_TEST

/* conn.c no pudo registrar el socket (y lo cerró): 0x01 */
START_TEST(test_attach_failure) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(4, &a);
    set_literal(c, &a);
    fk.attach_ok = false;

    const unsigned st = connect_start(c);
    ck_assert_int_eq(fk.attach, 1);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_GENERAL_FAILURE);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    ck_assert_int_eq(c->origin_fd, -1);
    ck_assert_int_eq(fk.deadline, 0);
    free_conn(c);
    close(l);
}
END_TEST

/* sin descriptores (EMFILE): 0x01 (decisión 14). El límite se restaura antes de verificar */
START_TEST(test_socket_failure_emfile) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(4, &a);
    set_literal(c, &a);
    struct rlimit old;
    ck_assert_int_eq(getrlimit(RLIMIT_NOFILE, &old), 0);
    const struct rlimit low = { .rlim_cur = (rlim_t)lowest_free_fd(), .rlim_max = old.rlim_max };

    const int set = setrlimit(RLIMIT_NOFILE, &low);
    const unsigned st = connect_start(c);
    const int restored = setrlimit(RLIMIT_NOFILE, &old);
    ck_assert_int_eq(set, 0);
    ck_assert_int_eq(restored, 0);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_GENERAL_FAILURE);
    ck_assert_int_eq(fk.attach, 0);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    free_conn(c);
    close(l);
}
END_TEST

/* ---- plazos ------------------------------------------------------------------- */

/* el plazo del intento es el menor entre el del intento y lo que queda del total */
START_TEST(test_attempt_deadline_capped_by_total) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(4, &a);
    set_literal(c, &a);
    c->connect.total_deadline = fake_now + 1500;     /* quedan 1,5 s del total */

    const unsigned st = connect_start(c);
    ck_assert_int_eq(fk.deadline, 1);
    ck_assert_int_eq(fk.deadline_ms, 1500);
    ck_assert_int_eq(c->connect.attempt_deadline, c->connect.total_deadline);
    ck_assert_uint_eq(st, CONN_CONNECTING);
    free_conn(c);
    close(l);
}
END_TEST

/* un SET del plazo por intento vale desde el intento siguiente (decisión 11) */
START_TEST(test_attempt_deadline_reads_config) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(4, &a);
    set_literal(c, &a);
    ck_assert_int_eq(config_set("connect_attempt_timeout_ms", "1000"), CONFIG_OK);

    const unsigned st = connect_start(c);
    ck_assert_int_eq(fk.deadline, 1);
    ck_assert_int_eq(fk.deadline_ms, 1000);
    ck_assert_uint_eq(st, CONN_CONNECTING);
    free_conn(c);
    close(l);
}
END_TEST

/* venció el total: no se intenta nada más y se responde el error del último intento */
START_TEST(test_total_expired_replies_last_error) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(4, &a);
    set_literal(c, &a);
    c->connect.total_deadline = fake_now - 1;
    c->connect.last_error     = SOCKS_REPLY_HOST_UNREACHABLE;

    const unsigned st = connect_start(c);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_HOST_UNREACHABLE);
    ck_assert_int_eq(fk.attach, 0);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    free_conn(c);
    close(l);
}
END_TEST

/*
 * El aviso de escritura llega con el intento ya vencido (el barrido de plazos de conn.c corre
 * después de los eventos): aunque el socket haya conectado, cuenta como vencimiento, 0x06.
 * Un milisegundo antes, el mismo aviso es un éxito (prueba 3).
 */
START_TEST(test_late_ready_is_timeout) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(4, &a);
    pending_origin(c, &a);
    wait_writable(c->origin_fd);
    fake_now = c->connect.attempt_deadline;          /* justo al vencer */

    const unsigned st = connect_ready(c);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_TTL_EXPIRED);
    ck_assert_int_eq(fk.succeed, 0);
    ck_assert_int_eq(fk.detach, 1);
    ck_assert_int_eq(c->origin_fd, -1);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    free_conn(c);
    close(l);
}
END_TEST

/* ---- varias candidatas (decisión 13) ------------------------------------------ */

/*
 * El total se vuelve a mirar antes de cada candidata: probar las anteriores consume tiempo.
 * El reloj avanza 600 ms por lectura y quedan 500 ms: la primera (rechazada por la política)
 * entra; para la segunda ya venció el total, y se responde el error de la primera (0x02).
 */
START_TEST(test_total_rechecked_per_candidate) {
    const struct sockaddr_in mng = loopback(1);
    policy_set_management((const struct sockaddr *)&mng);
    struct conn *c = new_conn();
    struct sockaddr_in good;
    const int l = listener(4, &good);
    struct sockaddr_in sa1, sa2;
    struct addrinfo n1, n2;
    candidate(&n2, &sa2, &good, NULL);
    candidate(&n1, &sa1, &mng, &n2);
    c->connect.next = &n1;
    c->connect.total_deadline = fake_now + 500;
    fake_step = 600;

    const unsigned st = connect_start(c);
    ck_assert_int_eq(fk.attach, 0);
    ck_assert_int_eq(fk.fail, 1);
    ck_assert_int_eq(fk.fail_code, SOCKS_REPLY_NOT_ALLOWED);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    free_conn(c);
    close(l);
}
END_TEST

/*
 * La primera no se puede iniciar (la política la rechaza, sin abrir un socket) y se pasa a
 * la siguiente dentro del mismo connect_start. Camino determinista: no depende del sistema
 * (R-19).
 */
START_TEST(test_next_candidate_after_immediate_failure) {
    const struct sockaddr_in mng = loopback(1);
    policy_set_management((const struct sockaddr *)&mng);
    struct conn *c = new_conn();
    struct sockaddr_in good;
    const int l = listener(4, &good);
    struct sockaddr_in sa1, sa2;
    struct addrinfo n1, n2;
    candidate(&n2, &sa2, &good, NULL);
    candidate(&n1, &sa1, &mng, &n2);
    c->connect.next = &n1;

    const unsigned st = drive(c, connect_start(c));
    ck_assert_int_eq(fk.succeed, 1);
    ck_assert_int_eq(fk.fail, 0);
    ck_assert_int_eq(fk.attach, 1);                   /* la prohibida no abrió socket */
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    ASSERT_ORIGIN(c, &good);
    free_conn(c);
    close(l);
}
END_TEST

/*
 * La primera quedó en curso y vence su plazo: connect_timeout la descarta y prueba la
 * siguiente, que conecta. Es el camino de una falla que llega después (por evento o por
 * plazo). La primera se arma a mano, en curso como la deja connect_start (la cola llena deja
 * el SYN sin respuesta): así ningún connect() de connect.c apunta a un destino que no
 * responde, y la prueba no depende del sistema (R-19).
 */
START_TEST(test_next_candidate_after_timeout) {
    struct conn *c = new_conn();
    struct sockaddr_in slow, good;
    const int ls = listener(0, &slow);
    const int first = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_eq(connect(first, (struct sockaddr *)&slow, sizeof(slow)), 0);
    const int lg = listener(4, &good);
    pending_origin(c, &slow);                         /* primera candidata, en curso */
    struct sockaddr_in sa2;
    struct addrinfo n2;
    candidate(&n2, &sa2, &good, NULL);
    c->connect.next = &n2;                            /* queda la segunda */

    const unsigned st = drive(c, connect_timeout(c));
    ck_assert_int_eq(fk.succeed, 1);
    ck_assert_int_eq(fk.fail, 0);
    ck_assert_int_eq(fk.detach, 1);
    ck_assert_int_eq(fk.attach, 1);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    ASSERT_ORIGIN(c, &good);
    free_conn(c);
    close(first);
    close(ls);
    close(lg);
}
END_TEST

/*
 * Una lista real de getaddrinfo(NULL, puerto), entregada con connect_ctx_set_resolved: se
 * recorre hasta la que conecta y la libera connect_ctx_destroy (valgrind). Se reordena para
 * que 127.0.0.1, la única que escucha, quede última.
 *
 * Por qué camino falla ::1 depende del sistema: sin IPv6, socket() falla en el acto; con
 * IPv6, connect() queda en curso y el rechazo llega por SO_ERROR. Por eso esta prueba no es
 * la evidencia de ninguno de los dos caminos: los prueban las dos anteriores (R-19).
 */
START_TEST(test_resolved_list_is_walked_and_freed) {
    struct conn *c = new_conn();
    struct sockaddr_in a;
    const int l = listener(4, &a);
    char port[8];
    snprintf(port, sizeof(port), "%u", ntohs(a.sin_port));
    const struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM,
                                    .ai_flags  = AI_NUMERICSERV };
    struct addrinfo *list = NULL;
    ck_assert_int_eq(getaddrinfo(NULL, port, &hints, &list), 0);
    /* deja la IPv4 al final */
    struct addrinfo **pp = &list, *v4 = NULL;
    while(*pp != NULL) {
        if((*pp)->ai_family == AF_INET && v4 == NULL) {
            v4  = *pp;
            *pp = v4->ai_next;
        } else {
            pp = &(*pp)->ai_next;
        }
    }
    ck_assert_ptr_nonnull(v4);
    ck_assert_ptr_nonnull(list);                      /* quedó ::1 adelante */
    v4->ai_next = NULL;
    *pp = v4;
    connect_ctx_set_resolved(&c->connect, list);

    const unsigned st = drive(c, connect_start(c));
    ck_assert_int_eq(fk.succeed, 1);
    ck_assert_int_eq(fk.fail, 0);
    ck_assert_uint_eq(st, CONN_REPLY_WRITE);
    ck_assert(fk.succeed_connected);
    ASSERT_ORIGIN(c, &a);                             /* la última que se intentó */
    free_conn(c);                                     /* connect_ctx_destroy libera la lista */
    close(l);
}
END_TEST

/* ---- suite -------------------------------------------------------------------- */

Suite *
suite(void) {
    Suite *s = suite_create("connect");

    TCase *one = tcase_create("candidata única");
    tcase_add_checked_fixture(one, setup, teardown);
    tcase_add_test(one, test_set_literal);
    tcase_add_test(one, test_start_attaches_nonblocking_socket);
    tcase_add_test(one, test_ready_succeeds_when_connected);
    tcase_add_test(one, test_ready_in_progress_keeps_waiting);
    tcase_add_test(one, test_timeout_replies_ttl_expired);
    tcase_add_test(one, test_ready_refused);
    tcase_add_test(one, test_start_then_refused);
    tcase_add_test(one, test_immediate_failure_closes_socket);
    tcase_add_test(one, test_policy_denies_management);
    tcase_add_test(one, test_unsupported_family);
    tcase_add_test(one, test_attach_failure);
    tcase_add_test(one, test_socket_failure_emfile);
    suite_add_tcase(s, one);

    TCase *deadlines = tcase_create("plazos");
    tcase_add_checked_fixture(deadlines, setup, teardown);
    tcase_add_test(deadlines, test_attempt_deadline_capped_by_total);
    tcase_add_test(deadlines, test_attempt_deadline_reads_config);
    tcase_add_test(deadlines, test_total_expired_replies_last_error);
    tcase_add_test(deadlines, test_late_ready_is_timeout);
    suite_add_tcase(s, deadlines);

    TCase *many = tcase_create("varias candidatas");
    tcase_add_checked_fixture(many, setup, teardown);
    tcase_add_test(many, test_next_candidate_after_immediate_failure);
    tcase_add_test(many, test_total_rechecked_per_candidate);
    tcase_add_test(many, test_next_candidate_after_timeout);
    tcase_add_test(many, test_resolved_list_is_walked_and_freed);
    suite_add_tcase(s, many);

    return s;
}

int
main(void) {
    SRunner *sr = srunner_create(suite());
    int number_failed;

    /* CK_ENV: igual que CK_NORMAL salvo que CK_VERBOSITY indique otra cosa */
    srunner_run_all(sr, CK_ENV);
    number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
