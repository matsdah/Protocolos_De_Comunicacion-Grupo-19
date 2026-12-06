/**
 * handshake_test.c - pruebas de handshake.c. Dueño: Tony.
 */
#include <arpa/inet.h>
#include <check.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "access_log.h"
#include "clock.h"
#include "config.h"
#include "conn.h"
#include "handshake.h"
#include "metrics.h"
#include "policy.h"
#include "resolver.h"
#include "selector.h"
#include "tests.h"
#include "users.h"

/**
 * Pruebas de handshake.c con un struct conn armado a mano: sin sockets de cliente ni
 * selector (contratos.md §11). Cuando una prueba necesita un origen, es un socket TCP
 * conectado por loopback (R-15). Se verifican los tres efectos de cada respuesta: los
 * bytes en buf[DIR_O2C], el contador de metrics y la línea de access.log (§8: un solo
 * lugar de llamada).
 *
 * El camino de un pedido a una IP literal termina en connect_start: se prueba con
 * connect.c (paso 3b). resolve_done se prueba con un job real del resolver.
 */

#define CAP CONFIG_BUFFER_MIN

static char log_path[] = "/tmp/handshake_test_XXXXXX";

/* ---- entorno ------------------------------------------------------------------ */

/** Lo que setup() ya tomó. release() libera exactamente eso, en orden inverso (R-25). */
static bool file_ready, log_ready, users_ready;

static void release(void){
    if(users_ready){
        users_destroy();
        users_ready = false;
    }
    if(log_ready){
        access_log_destroy();
        log_ready = false;
    }
    if(file_ready){
        unlink(log_path);
        file_ready = false;
    }
}

/** check no llama a teardown() si setup() falla: libera y después informa */
#define SETUP_CHECK(cond, msg) do {                 \
        if(!(cond)) {                               \
            release();                              \
            ck_abort_msg("setup: %s", (msg));       \
        }                                           \
    } while(0)

static void setup(void){
    file_ready = log_ready = users_ready = false;
    const struct socks5args args = { .disectors_enabled = false };
    config_init(&args, 500);
    metrics_init();
    strcpy(log_path, "/tmp/handshake_test_XXXXXX");
    const int fd = mkstemp(log_path);
    SETUP_CHECK(fd != -1, "mkstemp");
    close(fd);
    file_ready = true;
    log_ready = access_log_init(log_path);
    SETUP_CHECK(log_ready, "access_log_init");
    users_ready = users_init();
    SETUP_CHECK(users_ready, "users_init");
    SETUP_CHECK(users_add("juan", "s3cr3t") == USERS_OK, "users_add");
}

static void teardown(void){
    release();
}

/** conexión mínima, toda en cero salvo lo que conn.c fija al aceptar (R-06) */
static struct conn *new_conn(void){
    struct conn *c = calloc(1, sizeof(*c));
    ck_assert_ptr_nonnull(c);
    for(int d = 0; d < DIR_COUNT; d++){
        c->raw[d] = malloc(CAP);
        ck_assert_ptr_nonnull(c->raw[d]);
        buffer_init(&c->buf[d], CAP, c->raw[d]);
    }
    c->client_fd = -1;
    c->origin_fd = -1;
    c->id        = 7;
    struct sockaddr_in *in = (struct sockaddr_in *)&c->client_addr;
    in->sin_family = AF_INET;
    in->sin_port   = htons(53882);
    inet_pton(AF_INET, "192.0.2.50", &in->sin_addr);
    connect_ctx_init(&c->connect);
    return c;
}

static void free_conn(struct conn *c){
    if(c->origin_fd != -1){
        close(c->origin_fd);
    }
    connect_ctx_destroy(&c->connect);
    free(c->raw[DIR_C2O]);
    free(c->raw[DIR_O2C]);
    free(c);
}

static void feed(struct conn *c, const uint8_t *data, size_t n){
    size_t room;
    uint8_t *ptr = buffer_write_ptr(&c->buf[DIR_C2O], &room);
    ck_assert_uint_ge(room, n);
    memcpy(ptr, data, n);
    buffer_write_adv(&c->buf[DIR_C2O], (ssize_t)n);
}

/** lo que hay en el buffer, como macro para que check informe la línea de la prueba */
#define ASSERT_BUF(b, expected, n) do {                         \
        size_t avail_;                                          \
        const uint8_t *ptr_ = buffer_read_ptr((b), &avail_);    \
        ck_assert_uint_eq(avail_, (n));                         \
        ck_assert_mem_eq(ptr_, (expected), (n));                \
    } while(0)

#define ASSERT_EMPTY(b) do {                                    \
        size_t avail_;                                          \
        buffer_read_ptr((b), &avail_);                          \
        ck_assert_uint_eq(avail_, 0);                           \
    } while(0)

/**
 * Origen real: un socket TCP conectado por loopback, como el que deja connect.c antes
 * de llamar a handshake_succeed. Retorna el otro extremo, que cierra la prueba.
 */
static int connect_origin(struct conn *c){
    const int lfd = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_ne(lfd, -1);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = 0 };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ck_assert_int_eq(bind(lfd, (struct sockaddr *)&a, sizeof(a)), 0);
    ck_assert_int_eq(listen(lfd, 1), 0);
    socklen_t len = sizeof(a);
    ck_assert_int_eq(getsockname(lfd, (struct sockaddr *)&a, &len), 0);
    c->origin_fd = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_ne(c->origin_fd, -1);
    ck_assert_int_eq(connect(c->origin_fd, (struct sockaddr *)&a, sizeof(a)), 0);
    const int peer = accept(lfd, NULL, NULL);
    ck_assert_int_ne(peer, -1);
    close(lfd);
    return peer;
}

/** contenido de access.log; retorna la cantidad de líneas */
static int read_log(char *buf, size_t size){
    access_log_flush();
    FILE *f = fopen(log_path, "r");
    ck_assert_ptr_nonnull(f);
    const size_t n = fread(buf, 1, size - 1, f);
    fclose(f);
    buf[n] = '\0';
    int lines = 0;
    for(size_t i = 0; i < n; i++){
        lines += buf[i] == '\n';
    }
    return lines;
}

static uint64_t replies(enum socks_reply code){
    struct metrics_snapshot m;
    metrics_get(&m);
    return m.replies[code];
}

static uint64_t replies_total(void){
    struct metrics_snapshot m;
    metrics_get(&m);
    uint64_t t = 0;
    for(int i = 0; i < SOCKS_REPLY_COUNT; i++){
        t += m.replies[i];
    }
    return t;
}

/* ---- saludo ------------------------------------------------------------------- */

START_TEST(test_hello_no_auth_allowed){
    ck_assert_int_eq(config_set("allow_no_auth", "true"), CONFIG_OK);
    struct conn *c = new_conn();
    const uint8_t hello[] = { 0x05, 0x01, 0x00 };
    hello_read_init(c);
    feed(c, hello, sizeof(hello));

    const unsigned next = hello_read_process(c);
    const uint8_t expected[] = { 0x05, 0x00 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_HELLO_WRITE);
    ck_assert_uint_eq(hello_write_done(c), CONN_REQUEST_READ);
    free_conn(c);
}
END_TEST

START_TEST(test_hello_userpass){
    ck_assert_int_eq(config_set("allow_no_auth", "true"), CONFIG_OK);
    struct conn *c = new_conn();
    const uint8_t hello[] = { 0x05, 0x02, 0x00, 0x02 };
    hello_read_init(c);
    feed(c, hello, sizeof(hello));

    const unsigned next = hello_read_process(c);
    const uint8_t expected[] = { 0x05, 0x02 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_HELLO_WRITE);
    ck_assert_uint_eq(hello_write_done(c), CONN_AUTH_READ);
    free_conn(c);
}
END_TEST

/** sin 0x00 permitido (valor por defecto) y sin 0x02 ofrecido: 0xFF y LINGER */
START_TEST(test_hello_no_acceptable){
    struct conn *c = new_conn();
    const uint8_t hello[] = { 0x05, 0x01, 0x00 };
    hello_read_init(c);
    feed(c, hello, sizeof(hello));

    const unsigned next = hello_read_process(c);
    const uint8_t expected[] = { 0x05, 0xFF };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_HELLO_WRITE);
    ck_assert_uint_eq(hello_write_done(c), CONN_LINGER);
    free_conn(c);
}
END_TEST

/** sin métodos (NMETHODS = 0): también 0xFF y LINGER, no un cierre sin respuesta (R-03) */
START_TEST(test_hello_zero_methods){
    ck_assert_int_eq(config_set("allow_no_auth", "true"), CONFIG_OK);
    struct conn *c = new_conn();
    const uint8_t hello[] = { 0x05, 0x00 };
    hello_read_init(c);
    feed(c, hello, sizeof(hello));

    const unsigned next = hello_read_process(c);
    const uint8_t expected[] = { 0x05, 0xFF };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_HELLO_WRITE);
    ck_assert_uint_eq(hello_write_done(c), CONN_LINGER);
    free_conn(c);
}
END_TEST

/** allow_no_auth se lee al elegir: un SET vale para la conexión siguiente */
START_TEST(test_hello_reads_config_now){
    const uint8_t hello[] = { 0x05, 0x01, 0x00 };
    struct conn *a = new_conn();
    hello_read_init(a);
    feed(a, hello, sizeof(hello));
    hello_read_process(a);
    ck_assert_int_eq(config_set("allow_no_auth", "true"), CONFIG_OK);
    struct conn *b = new_conn();
    hello_read_init(b);
    feed(b, hello, sizeof(hello));
    hello_read_process(b);

    const uint8_t no[] = { 0x05, 0xFF }, yes[] = { 0x05, 0x00 };
    ASSERT_BUF(&b->buf[DIR_O2C], yes, sizeof(yes));
    ASSERT_BUF(&a->buf[DIR_O2C], no, sizeof(no));
    free_conn(a);
    free_conn(b);
}
END_TEST

START_TEST(test_hello_incomplete){
    struct conn *c = new_conn();
    const uint8_t part[] = { 0x05, 0x02, 0x00 };
    hello_read_init(c);
    feed(c, part, sizeof(part));

    ck_assert_uint_eq(hello_read_process(c), CONN_HELLO_READ);
    ASSERT_EMPTY(&c->buf[DIR_O2C]);
    free_conn(c);
}
END_TEST

/** no es SOCKSv5: se cierra sin responder */
START_TEST(test_hello_invalid){
    struct conn *c = new_conn();
    const uint8_t hello[] = { 0x04, 0x01, 0x00 };
    hello_read_init(c);
    feed(c, hello, sizeof(hello));

    ck_assert_uint_eq(hello_read_process(c), CONN_ERROR);
    ASSERT_EMPTY(&c->buf[DIR_O2C]);
    free_conn(c);
}
END_TEST

/** lo que llega pegado al saludo queda para REQUEST_READ (after_event lo procesa) */
START_TEST(test_hello_leaves_request_bytes){
    ck_assert_int_eq(config_set("allow_no_auth", "true"), CONFIG_OK);
    struct conn *c = new_conn();
    const uint8_t stream[] = { 0x05, 0x01, 0x00, 0x05, 0x01, 0x00, 0x01, 127 };
    hello_read_init(c);
    feed(c, stream, sizeof(stream));

    const unsigned next = hello_read_process(c);
    ASSERT_BUF(&c->buf[DIR_C2O], stream + 3, sizeof(stream) - 3);
    ck_assert_uint_eq(next, CONN_HELLO_WRITE);
    free_conn(c);
}
END_TEST

/* ---- pedido ------------------------------------------------------------------- */

/** BIND: 0x07 después de leer el pedido completo; se registra y se cuenta */
START_TEST(test_request_cmd_not_supported){
    struct conn *c = new_conn();
    const uint8_t req[] = { 0x05, 0x02, 0x00, 0x01, 1, 2, 3, 4, 0x00, 0x50 };
    request_read_init(c);
    feed(c, req, sizeof(req));

    const unsigned next = request_read_process(c);
    const uint8_t expected[] = { 0x05, 0x07, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    ck_assert(c->has_request);
    ck_assert_uint_eq(replies(SOCKS_REPLY_CMD_NOT_SUPPORTED), 1);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tREJECT\t7\t-\t192.0.2.50:53882\t-\t-\t07\t-\t-\t-\n"));
    ck_assert(!c->connected);
    free_conn(c);
}
END_TEST

/** ATYP desconocido: 0x08, sin pedido válido */
START_TEST(test_request_atyp_not_supported){
    struct conn *c = new_conn();
    const uint8_t req[] = { 0x05, 0x01, 0x00, 0x05, 1, 2, 3, 4, 0x00, 0x50 };
    request_read_init(c);
    feed(c, req, sizeof(req));

    const unsigned next = request_read_process(c);
    const uint8_t expected[] = { 0x05, 0x08, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    ck_assert(!c->has_request);
    ck_assert_uint_eq(replies(SOCKS_REPLY_ATYP_NOT_SUPPORTED), 1);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tREJECT\t7\t-\t192.0.2.50:53882\t-\t-\t08\t"));
    free_conn(c);
}
END_TEST

START_TEST(test_request_bad_version){
    struct conn *c = new_conn();
    const uint8_t req[] = { 0x04, 0x01, 0x00, 0x01, 1, 2, 3, 4, 0x00, 0x50 };
    request_read_init(c);
    feed(c, req, sizeof(req));

    const unsigned next = request_read_process(c);
    const uint8_t expected[] = { 0x05, 0x01, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    ck_assert_uint_eq(replies(SOCKS_REPLY_GENERAL_FAILURE), 1);
    free_conn(c);
}
END_TEST

START_TEST(test_request_incomplete){
    struct conn *c = new_conn();
    const uint8_t part[] = { 0x05, 0x01, 0x00, 0x01, 1, 2 };
    request_read_init(c);
    feed(c, part, sizeof(part));

    ck_assert_uint_eq(request_read_process(c), CONN_REQUEST_READ);
    ASSERT_EMPTY(&c->buf[DIR_O2C]);
    ck_assert_uint_eq(replies_total(), 0);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 0);
    free_conn(c);
}
END_TEST

/** sin pool de DNS (o con la cola llena) se responde 0x01; el registro lleva el FQDN */
START_TEST(test_request_fqdn_resolver_unavailable){
    struct conn *c = new_conn();
    const uint8_t req[] = { 0x05, 0x01, 0x00, 0x03, 11, 'e', 'x', 'a', 'm', 'p', 'l', 'e',
                            '.', 'o', 'r', 'g', 0x01, 0xBB };
    request_read_init(c);
    feed(c, req, sizeof(req));

    const unsigned next = request_read_process(c);
    const uint8_t expected[] = { 0x05, 0x01, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    ck_assert_ptr_null(c->dns_job);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tREJECT\t7\t-\t192.0.2.50:53882"
                                      "\texample.org:443\t-\t01\t"));
    free_conn(c);
}
END_TEST

/** el CMD se revisa antes de resolver: un BIND con FQDN no llega al DNS */
START_TEST(test_request_cmd_checked_before_resolving){
    struct conn *c = new_conn();
    const uint8_t req[] = { 0x05, 0x03, 0x00, 0x03, 3, 'a', '.', 'b', 0x00, 0x35 };
    request_read_init(c);
    feed(c, req, sizeof(req));

    const unsigned next = request_read_process(c);
    const uint8_t expected[] = { 0x05, 0x07, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    ck_assert_ptr_null(c->dns_job);
    free_conn(c);
}
END_TEST

/* ---- autenticación (RFC 1929) ------------------------------------------------ */

/** 01 | 04 "juan" | 06 "s3cr3t" */
static const uint8_t AUTH_JUAN[] = {
    0x01, 0x04, 'j', 'u', 'a', 'n', 0x06, 's', '3', 'c', 'r', '3', 't',
};

static uint64_t auth_failed(void){
    struct metrics_snapshot m;
    metrics_get(&m);
    return m.auth_failed;
}

/** credenciales válidas: 01 00, autenticado, el nombre copiado, sin métrica ni registro */
START_TEST(test_auth_ok){
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, AUTH_JUAN, sizeof(AUTH_JUAN));

    const unsigned next = auth_read_process(c);
    const uint8_t expected[] = { 0x01, 0x00 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_AUTH_WRITE);
    ck_assert(c->authenticated);
    ck_assert_str_eq(c->username, "juan");
    ck_assert_uint_eq(auth_failed(), 0);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 0);
    ck_assert_uint_eq(auth_write_done(c), CONN_REQUEST_READ);
    free_conn(c);
}
END_TEST

/**
 * La contraseña no queda en el parser después de validarla. Se exige antes que se haya
 * validado: un parser sin usar ya está en cero.
 */
START_TEST(test_auth_wipes_password){
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, AUTH_JUAN, sizeof(AUTH_JUAN));
    ck_assert_uint_eq(auth_read_process(c), CONN_AUTH_WRITE);
    ck_assert(c->authenticated);

    static const char zero[sizeof(c->parser.auth.password)] = { 0 };
    ck_assert_mem_eq(c->parser.auth.password, zero, sizeof(zero));
    ck_assert_uint_eq(c->parser.auth.plen, 0);
    free_conn(c);
}
END_TEST

/**
 * Contraseña equivocada: 01 01, sin autenticar, una métrica y una línea AUTH_FAIL con el
 * nombre que se intentó; después se cierra (RFC 1929 §2).
 */
START_TEST(test_auth_bad_password){
    static const uint8_t msg[] = { 0x01, 0x04, 'j', 'u', 'a', 'n', 0x04, 'm', 'a', 'l', 'a' };
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, msg, sizeof(msg));

    const unsigned next = auth_read_process(c);
    const uint8_t expected[] = { 0x01, 0x01 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_AUTH_WRITE);
    ck_assert(!c->authenticated);
    ck_assert_uint_eq(auth_failed(), 1);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tAUTH_FAIL\t7\tjuan\t192.0.2.50:53882\t"));
    ck_assert_uint_eq(auth_write_done(c), CONN_LINGER);
    free_conn(c);
}
END_TEST

/** usuario que no existe: lo mismo, con el nombre que se intentó */
START_TEST(test_auth_unknown_user){
    static const uint8_t msg[] = { 0x01, 0x03, 'a', 'n', 'a', 0x06, 's', '3', 'c', 'r', '3', 't' };
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, msg, sizeof(msg));

    auth_read_process(c);
    const uint8_t expected[] = { 0x01, 0x01 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert(!c->authenticated);
    ck_assert_str_eq(c->username, "ana");
    ck_assert_uint_eq(auth_failed(), 1);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tAUTH_FAIL\t7\tana\t"));
    free_conn(c);
}
END_TEST

/**
 * La contraseña se compara con su largo: "s3cr3t" seguido de un byte cero y más bytes no es
 * "s3cr3t" (users.h).
 */
START_TEST(test_auth_compares_with_length){
    static const uint8_t msg[] = { 0x01, 0x04, 'j', 'u', 'a', 'n',
                                   0x08, 's', '3', 'c', 'r', '3', 't', 0x00, 'x' };
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, msg, sizeof(msg));

    auth_read_process(c);
    const uint8_t expected[] = { 0x01, 0x01 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert(!c->authenticated);
    free_conn(c);
}
END_TEST

/**
 * Un nombre con un byte cero nunca es un usuario (decisión 18: ASCII imprimible), así que
 * falla: se responde, se cuenta y se registra AUTH_FAIL con el nombre entero y el cero
 * escapado (R-29).
 */
START_TEST(test_auth_name_with_zero_byte){
    static const uint8_t msg[] = { 0x01, 0x05, 'j', 'u', 0x00, 'a', 'n',
                                   0x06, 's', '3', 'c', 'r', '3', 't' };
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, msg, sizeof(msg));

    ck_assert_uint_eq(auth_read_process(c), CONN_AUTH_WRITE);
    const uint8_t expected[] = { 0x01, 0x01 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert(!c->authenticated);
    ck_assert_uint_eq(auth_failed(), 1);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tAUTH_FAIL\t7\tju\\x00an\t"));
    free_conn(c);
}
END_TEST

/** un nombre que empieza con un cero no se toma por anónimo ("-") (R-29) */
START_TEST(test_auth_name_starts_with_zero_byte){
    static const uint8_t msg[] = { 0x01, 0x04, 0x00, 'a', 'b', 'c', 0x01, 'x' };
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, msg, sizeof(msg));

    ck_assert_uint_eq(auth_read_process(c), CONN_AUTH_WRITE);
    ck_assert(!c->authenticated);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tAUTH_FAIL\t7\t\\x00abc\t"));
    free_conn(c);
}
END_TEST

/** mensaje incompleto: espera, sin escribir, contar ni registrar */
START_TEST(test_auth_incomplete){
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, AUTH_JUAN, 5);

    ck_assert_uint_eq(auth_read_process(c), CONN_AUTH_READ);
    ASSERT_EMPTY(&c->buf[DIR_O2C]);
    ck_assert_uint_eq(auth_failed(), 0);
    feed(c, AUTH_JUAN + 5, sizeof(AUTH_JUAN) - 5);
    ck_assert_uint_eq(auth_read_process(c), CONN_AUTH_WRITE);
    ck_assert(c->authenticated);
    free_conn(c);
}
END_TEST

/** mal formado (VER 0x05): se cierra sin responder; no son credenciales, no se cuenta */
START_TEST(test_auth_malformed){
    static const uint8_t msg[] = { 0x05, 0x04, 'j', 'u', 'a', 'n' };
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, msg, sizeof(msg));

    ck_assert_uint_eq(auth_read_process(c), CONN_ERROR);
    ASSERT_EMPTY(&c->buf[DIR_O2C]);
    ck_assert_uint_eq(auth_failed(), 0);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 0);
    free_conn(c);
}
END_TEST

/** lo que llega pegado a la autenticación (el pedido) queda para REQUEST_READ */
START_TEST(test_auth_leaves_request_bytes){
    static const uint8_t req[] = { 0x05, 0x01, 0x00, 0x01, 127, 0, 0, 1, 0, 80 };
    struct conn *c = new_conn();
    auth_read_init(c);
    feed(c, AUTH_JUAN, sizeof(AUTH_JUAN));
    feed(c, req, sizeof(req));

    ck_assert_uint_eq(auth_read_process(c), CONN_AUTH_WRITE);
    ASSERT_BUF(&c->buf[DIR_C2O], req, sizeof(req));
    free_conn(c);
}
END_TEST

/** sin lugar para la respuesta (error de programación): CONN_ERROR, sin contar ni registrar */
START_TEST(test_auth_without_room_is_error){
    static const uint8_t msg[] = { 0x01, 0x04, 'j', 'u', 'a', 'n', 0x04, 'm', 'a', 'l', 'a' };
    struct conn *c = new_conn();
    size_t room;
    buffer_write_ptr(&c->buf[DIR_O2C], &room);
    buffer_write_adv(&c->buf[DIR_O2C], (ssize_t)(room - 1));
    auth_read_init(c);
    feed(c, msg, sizeof(msg));

    ck_assert_uint_eq(auth_read_process(c), CONN_ERROR);
    ck_assert_uint_eq(auth_failed(), 0);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 0);
    free_conn(c);
}
END_TEST

/* ---- respuesta al pedido ------------------------------------------------------ */

START_TEST(test_fail_replies_counts_and_logs){
    struct conn *c = new_conn();

    const unsigned next = handshake_fail(c, SOCKS_REPLY_CONNECTION_REFUSED);
    const uint8_t expected[] = { 0x05, 0x05, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    ck_assert_int_eq(c->reply, SOCKS_REPLY_CONNECTION_REFUSED);
    ck_assert_uint_eq(replies(SOCKS_REPLY_CONNECTION_REFUSED), 1);
    ck_assert_uint_eq(replies_total(), 1);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tREJECT\t7\t"));
    ck_assert(!c->connected);
    free_conn(c);
}
END_TEST

/** handshake_fail nunca responde éxito ni un código fuera del RFC: responde 0x01 */
START_TEST(test_fail_never_success){
    const unsigned codes[] = { SOCKS_REPLY_SUCCEEDED, SOCKS_REPLY_COUNT, 0xFF };
    for(size_t i = 0; i < N(codes); i++){
        struct conn *c = new_conn();
        handshake_fail(c, (enum socks_reply)codes[i]);
        const uint8_t expected[] = { 0x05, 0x01, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
        ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
        ck_assert(!c->connected);
        free_conn(c);
    }
    ck_assert_uint_eq(replies(SOCKS_REPLY_GENERAL_FAILURE), N(codes));
    ck_assert_uint_eq(replies(SOCKS_REPLY_SUCCEEDED), 0);
}
END_TEST

/** BND.ADDR y BND.PORT: la dirección local del socket conectado al origen (getsockname) */
START_TEST(test_succeed_reports_bound_address){
    struct conn *c = new_conn();
    const int peer = connect_origin(c);
    struct sockaddr_in local;
    socklen_t len = sizeof(local);
    ck_assert_int_eq(getsockname(c->origin_fd, (struct sockaddr *)&local, &len), 0);
    const uint8_t *addr = (const uint8_t *)&local.sin_addr;
    const uint8_t *port = (const uint8_t *)&local.sin_port;

    const unsigned next = handshake_succeed(c);
    const uint8_t expected[] = { 0x05, 0x00, 0x00, 0x01,
                                 addr[0], addr[1], addr[2], addr[3], port[0], port[1] };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_ne(local.sin_port, 0);
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    ck_assert(c->connected);
    ck_assert_int_eq(c->reply, SOCKS_REPLY_SUCCEEDED);
    ck_assert_uint_eq(replies(SOCKS_REPLY_SUCCEEDED), 1);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tCONNECT\t7\t"));
    close(peer);
    free_conn(c);
}
END_TEST

/** sin origen no hay éxito que anunciar: 0x01, sin connected, cuenta como rechazo (R-15) */
START_TEST(test_succeed_without_origin_rejects){
    struct conn *c = new_conn();

    const unsigned next = handshake_succeed(c);
    const uint8_t expected[] = { 0x05, 0x01, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    ck_assert(!c->connected);
    ck_assert_int_eq(c->reply, SOCKS_REPLY_GENERAL_FAILURE);
    ck_assert_uint_eq(replies(SOCKS_REPLY_SUCCEEDED), 0);
    ck_assert_uint_eq(replies(SOCKS_REPLY_GENERAL_FAILURE), 1);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tREJECT\t7\t"));
    ck_assert_uint_eq(reply_write_done(c), CONN_LINGER);
    free_conn(c);
}
END_TEST

/**
 * Un fd del que no sale una dirección IP local: getsockname falla (una tubería) o
 * devuelve otra familia (AF_UNIX). En ningún caso se informa 0.0.0.0:0 como éxito.
 */
START_TEST(test_succeed_without_local_address_rejects){
    int fds[2][2];
    ck_assert_int_eq(pipe(fds[0]), 0);
    ck_assert_int_eq(socketpair(AF_UNIX, SOCK_STREAM, 0, fds[1]), 0);
    for(size_t i = 0; i < N(fds); i++){
        struct conn *c = new_conn();
        c->origin_fd = fds[i][0];

        handshake_succeed(c);
        const uint8_t expected[] = { 0x05, 0x01, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
        ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
        ck_assert(!c->connected);
        free_conn(c);                           // cierra fds[i][0]
        close(fds[i][1]);
    }
    ck_assert_uint_eq(replies(SOCKS_REPLY_SUCCEEDED), 0);
    ck_assert_uint_eq(replies(SOCKS_REPLY_GENERAL_FAILURE), N(fds));
}
END_TEST

/** sin lugar para la respuesta (error de programación): CONN_ERROR, sin contar ni registrar */
START_TEST(test_reply_without_room_is_error){
    struct conn *c = new_conn();
    const int peer = connect_origin(c);
    size_t room;
    buffer_write_ptr(&c->buf[DIR_O2C], &room);
    buffer_write_adv(&c->buf[DIR_O2C], (ssize_t)(room - 5));

    ck_assert_uint_eq(handshake_fail(c, SOCKS_REPLY_HOST_UNREACHABLE), CONN_ERROR);
    ck_assert_uint_eq(handshake_succeed(c), CONN_ERROR);
    ck_assert_uint_eq(replies_total(), 0);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 0);
    ck_assert(!c->connected);
    close(peer);
    free_conn(c);
}
END_TEST

START_TEST(test_reply_write_done){
    struct conn *ok = new_conn(), *bad = new_conn(), *fresh = new_conn();
    const int peer = connect_origin(ok);
    handshake_succeed(ok);
    handshake_fail(bad, SOCKS_REPLY_HOST_UNREACHABLE);

    ck_assert_uint_eq(reply_write_done(ok), CONN_COPY);
    ck_assert_uint_eq(reply_write_done(bad), CONN_LINGER);
    // recién creada: reply vale 0 por el calloc, pero no hubo éxito
    ck_assert_uint_eq(reply_write_done(fresh), CONN_LINGER);
    close(peer);
    free_conn(ok);
    free_conn(bad);
    free_conn(fresh);
}
END_TEST

START_TEST(test_resolve_timeout){
    struct conn *c = new_conn();

    const unsigned next = resolve_timeout(c);
    const uint8_t expected[] = { 0x05, 0x01, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    free_conn(c);
}
END_TEST

/* ---- resolve_done con un job real ---------------------------------------------- */

/**
 * Un selector y un pool de un hilo de verdad: el aviso llega como en conn.c. dns_fds[0] es
 * el "cliente": el aviso viaja por su número.
 */
static fd_selector dns_selector;
static int         dns_fds[2] = { -1, -1 };
static bool        dns_selector_lib, dns_pool, dns_registered;

static void dns_block(struct selector_key *key){
    *(bool *)key->data = true;
}

static const struct fd_handler dns_handler = { .handle_block = dns_block };
static bool dns_arrived;

static void dns_release(void){
    policy_set_management(NULL);
    if(dns_pool){
        resolver_destroy();
        dns_pool = false;
    }
    if(dns_registered){
        selector_unregister_fd(dns_selector, dns_fds[0]);
        dns_registered = false;
    }
    if(dns_selector != NULL){
        selector_destroy(dns_selector);
        dns_selector = NULL;
    }
    if(dns_selector_lib){
        selector_close();
        dns_selector_lib = false;
    }
    for(int k = 0; k < 2; k++){
        if(dns_fds[k] != -1){
            close(dns_fds[k]);
            dns_fds[k] = -1;
        }
    }
    release();
}

#define DNS_CHECK(cond, msg) do {                   \
        if(!(cond)) {                               \
            dns_release();                          \
            ck_abort_msg("setup: %s", (msg));       \
        }                                           \
    } while(0)

static void dns_setup(void){
    setup();
    dns_selector = NULL;
    dns_selector_lib = dns_pool = dns_registered = dns_arrived = false;
    const struct selector_init conf = {
        .signal         = SIGALRM,
        .select_timeout = { .tv_sec = 0, .tv_nsec = 50 * 1000 * 1000 },
    };
    dns_selector_lib = selector_init(&conf) == SELECTOR_SUCCESS;
    DNS_CHECK(dns_selector_lib, "selector_init");
    dns_selector = selector_new(64);
    DNS_CHECK(dns_selector != NULL, "selector_new");
    DNS_CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, dns_fds) == 0, "socketpair");
    dns_registered = selector_register(dns_selector, dns_fds[0], &dns_handler, OP_NOOP,
                                       &dns_arrived) == SELECTOR_SUCCESS;
    DNS_CHECK(dns_registered, "selector_register");
    // Después del selector: los hilos heredan su máscara (resolver.h).
    dns_pool = resolver_init(1, 4);
    DNS_CHECK(dns_pool, "resolver_init");
}

static void dns_teardown(void){
    dns_release();
}

/**
 * Pedido con FQDN "127.0.0.1" (getaddrinfo lo resuelve sin DNS): queda en RESOLVING con un
 * job; al llegar el aviso, resolve_done lo retira (dns_job en NULL), entrega la lista a
 * connect_ctx y llama a connect_start. Para no depender de conn.c, la candidata es la
 * dirección de la administración: la política la rechaza antes de crear un socket (0x02,
 * decisión 15) y el registro muestra que se consideró. La lista la libera free_conn con
 * connect_ctx_destroy (valgrind).
 */
/** pide "127.0.0.1" por nombre y espera el aviso del pool: la conexión queda en RESOLVING */
static struct conn *resolving_conn(void){
    static const uint8_t req[] = { 0x05, 0x01, 0x00, 0x03, 9, '1', '2', '7', '.', '0', '.',
                                   '0', '.', '1', 0x00, 0x50 };
    struct conn *c = new_conn();
    c->selector  = dns_selector;
    c->client_fd = dns_fds[0];
    request_read_init(c);
    feed(c, req, sizeof(req));

    ck_assert_uint_eq(request_read_process(c), CONN_RESOLVING);
    ck_assert_ptr_nonnull(c->dns_job);
    for(int i = 0; i < 100 && !dns_arrived; i++) {      // hasta 5 s: solo detecta un cuelgue
        ck_assert_int_eq(selector_select(dns_selector), SELECTOR_SUCCESS);
    }
    ck_assert_msg(dns_arrived, "el aviso del resolver no llegó");
    return c;
}

START_TEST(test_resolve_done_connects_to_result){
    struct sockaddr_in mng = { .sin_family = AF_INET, .sin_port = htons(80) };
    inet_pton(AF_INET, "127.0.0.1", &mng.sin_addr);
    policy_set_management((const struct sockaddr *)&mng);
    struct conn *c = resolving_conn();
    c->deadline = clock_now_ms() + 60 * 1000;           // como lo fija conn.c al llegar

    const unsigned next = resolve_done(c);
    ck_assert_ptr_null(c->dns_job);
    ck_assert_ptr_nonnull(c->connect.resolved);         // la lista es de connect_ctx
    ck_assert_int_eq(c->origin_fd, -1);                 // no se creó ningún socket
    const uint8_t expected[] = { 0x05, 0x02, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tREJECT\t7\t-\t192.0.2.50:53882"
                                      "\t127.0.0.1:80\t127.0.0.1:80\t02\t"));
    free_conn(c);
}
END_TEST

/**
 * El aviso llega con el plazo del DNS ya vencido, antes de que conn_tick lo vea (main.c
 * atiende el selector primero): se responde 0x01, como resolve_timeout, se retira el job,
 * se libera la lista (no pasa a connect_ctx) y no se considera ninguna candidata (R-38).
 */
START_TEST(test_resolve_done_after_deadline){
    struct conn *c = resolving_conn();
    c->deadline = clock_now_ms() - 1;

    const unsigned next = resolve_done(c);
    ck_assert_ptr_null(c->dns_job);
    ck_assert_ptr_null(c->connect.resolved);            // la lista ya se liberó
    ck_assert_int_eq(c->origin_fd, -1);
    const uint8_t expected[] = { 0x05, 0x01, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_BUF(&c->buf[DIR_O2C], expected, sizeof(expected));
    ck_assert_uint_eq(next, CONN_REPLY_WRITE);
    char log[4096];
    ck_assert_int_eq(read_log(log, sizeof(log)), 1);
    ck_assert_ptr_nonnull(strstr(log, "\tREJECT\t7\t-\t192.0.2.50:53882\t127.0.0.1:80\t-\t01\t"));
    free_conn(c);
}
END_TEST

/* ---- suite -------------------------------------------------------------------- */

static Suite *suite(void){
    Suite *s = suite_create("handshake");

    TCase *hello = tcase_create("saludo");
    tcase_add_checked_fixture(hello, setup, teardown);
    tcase_add_test(hello, test_hello_no_auth_allowed);
    tcase_add_test(hello, test_hello_userpass);
    tcase_add_test(hello, test_hello_no_acceptable);
    tcase_add_test(hello, test_hello_zero_methods);
    tcase_add_test(hello, test_hello_reads_config_now);
    tcase_add_test(hello, test_hello_incomplete);
    tcase_add_test(hello, test_hello_invalid);
    tcase_add_test(hello, test_hello_leaves_request_bytes);
    suite_add_tcase(s, hello);

    TCase *auth = tcase_create("autenticación");
    tcase_add_checked_fixture(auth, setup, teardown);
    tcase_add_test(auth, test_auth_ok);
    tcase_add_test(auth, test_auth_wipes_password);
    tcase_add_test(auth, test_auth_bad_password);
    tcase_add_test(auth, test_auth_unknown_user);
    tcase_add_test(auth, test_auth_compares_with_length);
    tcase_add_test(auth, test_auth_name_with_zero_byte);
    tcase_add_test(auth, test_auth_name_starts_with_zero_byte);
    tcase_add_test(auth, test_auth_incomplete);
    tcase_add_test(auth, test_auth_malformed);
    tcase_add_test(auth, test_auth_leaves_request_bytes);
    tcase_add_test(auth, test_auth_without_room_is_error);
    suite_add_tcase(s, auth);

    TCase *req = tcase_create("pedido");
    tcase_add_checked_fixture(req, setup, teardown);
    tcase_add_test(req, test_request_cmd_not_supported);
    tcase_add_test(req, test_request_atyp_not_supported);
    tcase_add_test(req, test_request_bad_version);
    tcase_add_test(req, test_request_incomplete);
    tcase_add_test(req, test_request_fqdn_resolver_unavailable);
    tcase_add_test(req, test_request_cmd_checked_before_resolving);
    suite_add_tcase(s, req);

    TCase *reply = tcase_create("respuesta");
    tcase_add_checked_fixture(reply, setup, teardown);
    tcase_add_test(reply, test_fail_replies_counts_and_logs);
    tcase_add_test(reply, test_fail_never_success);
    tcase_add_test(reply, test_succeed_reports_bound_address);
    tcase_add_test(reply, test_succeed_without_origin_rejects);
    tcase_add_test(reply, test_succeed_without_local_address_rejects);
    tcase_add_test(reply, test_reply_without_room_is_error);
    tcase_add_test(reply, test_reply_write_done);
    tcase_add_test(reply, test_resolve_timeout);
    suite_add_tcase(s, reply);

    TCase *dns = tcase_create("resolución");
    tcase_add_checked_fixture(dns, dns_setup, dns_teardown);
    tcase_set_timeout(dns, 10);
    tcase_add_test(dns, test_resolve_done_connects_to_result);
    tcase_add_test(dns, test_resolve_done_after_deadline);
    suite_add_tcase(s, dns);

    return s;
}

int main(void){
    SRunner *sr = srunner_create(suite());
    // CK_ENV: como CK_NORMAL, salvo que CK_VERBOSITY indique otra cosa.
    srunner_run_all(sr, CK_ENV);
    const int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
