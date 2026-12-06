/**
 * reply_test.c - pruebas de reply.c. Dueño: Tony.
 */
#include <arpa/inet.h>
#include <check.h>
#include <errno.h>
#include <netdb.h>
#include <stdlib.h>
#include <string.h>

#include "reply.h"
#include "tests.h"

/** sin _GNU_SOURCE glibc no lo define; su valor en glibc es -5 (R-35) */
#ifndef EAI_NODATA
#define EAI_NODATA (-5)
#endif

/**
 * Pruebas de la respuesta al pedido (RFC 1928 §6) y del mapeo de errores
 * (decisión 14).
 *
 * En las de reply_marshall la primera aserción verifica los bytes escritos y la
 * segunda, el valor de retorno: contra un stub que no escribe, la falla señala la
 * respuesta que falta. Los sockaddr de prueba empiezan en cero (R-06).
 */

#define CAP 64

/* ---- auxiliares --------------------------------------------------------------- */

/**
 * Verifica que en el buffer quedan exactamente `n` bytes iguales a `expected`. Es
 * una macro para que check informe la línea de la prueba y no la de un auxiliar.
 */
#define ASSERT_LEFTOVER(b, expected, n) do {                    \
        size_t avail_;                                          \
        const uint8_t *ptr_ = buffer_read_ptr((b), &avail_);    \
        ck_assert_uint_eq(avail_, (n));                         \
        ck_assert_mem_eq(ptr_, (expected), (n));                \
    } while(0)

static struct sockaddr_storage ipv4(const char *ip, const uint16_t port){
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof(ss));
    struct sockaddr_in *in = (struct sockaddr_in *)&ss;
    in->sin_family = AF_INET;
    in->sin_port   = htons(port);
    ck_assert_int_eq(inet_pton(AF_INET, ip, &in->sin_addr), 1);
    return ss;
}

static struct sockaddr_storage ipv6(const char *ip, const uint16_t port){
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof(ss));
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;
    in6->sin6_family = AF_INET6;
    in6->sin6_port   = htons(port);
    ck_assert_int_eq(inet_pton(AF_INET6, ip, &in6->sin6_addr), 1);
    return ss;
}

/* ---- errno → REP -------------------------------------------------------------- */

START_TEST(test_errno_connection_refused){
    ck_assert_int_eq(reply_from_errno(ECONNREFUSED), SOCKS_REPLY_CONNECTION_REFUSED);
    ck_assert_int_eq(reply_from_errno(ECONNRESET),   SOCKS_REPLY_CONNECTION_REFUSED);
}
END_TEST

START_TEST(test_errno_network_unreachable){
    ck_assert_int_eq(reply_from_errno(ENETUNREACH), SOCKS_REPLY_NETWORK_UNREACHABLE);
    // red caída: como inalcanzable (R-08)
    ck_assert_int_eq(reply_from_errno(ENETDOWN), SOCKS_REPLY_NETWORK_UNREACHABLE);
}
END_TEST

START_TEST(test_errno_host_unreachable){
    ck_assert_int_eq(reply_from_errno(EHOSTUNREACH), SOCKS_REPLY_HOST_UNREACHABLE);
#ifdef EHOSTDOWN
    // host caído: como inalcanzable (R-08)
    ck_assert_int_eq(reply_from_errno(EHOSTDOWN), SOCKS_REPLY_HOST_UNREACHABLE);
#endif
}
END_TEST

START_TEST(test_errno_timeout){
    ck_assert_int_eq(reply_from_errno(ETIMEDOUT), SOCKS_REPLY_TTL_EXPIRED);
}
END_TEST

START_TEST(test_errno_family_not_supported){
    ck_assert_int_eq(reply_from_errno(EAFNOSUPPORT), SOCKS_REPLY_ATYP_NOT_SUPPORTED);
}
END_TEST

/** falta de memoria o de descriptores → 0x01 */
START_TEST(test_errno_resources){
    const int errs[] = { EMFILE, ENFILE, ENOMEM, ENOBUFS };
    for(size_t i = 0; i < N(errs); i++){
        ck_assert_msg(reply_from_errno(errs[i]) == SOCKS_REPLY_GENERAL_FAILURE,
                      "errno %d", errs[i]);
    }
}
END_TEST

/**
 * Lo que la decisión 14 no nombra → 0x01. EACCES y EPERM también: 0x02 queda para la política
 * del proxy (R-08).
 */
START_TEST(test_errno_unlisted){
    const int errs[] = { 0, -1, EINVAL, EACCES, EPERM, EADDRNOTAVAIL, 99999 };
    for(size_t i = 0; i < N(errs); i++){
        ck_assert_msg(reply_from_errno(errs[i]) == SOCKS_REPLY_GENERAL_FAILURE,
                      "errno %d", errs[i]);
    }
}
END_TEST

/** ningún error se traduce en éxito, y todo resultado es un código del RFC */
START_TEST(test_errno_never_success){
    for(int err = -100; err <= 4200; err++){
        const enum socks_reply r = reply_from_errno(err);
        ck_assert_msg(r != SOCKS_REPLY_SUCCEEDED && (unsigned)r < SOCKS_REPLY_COUNT,
                      "errno %d -> 0x%02X", err, r);
    }
}
END_TEST

/* ---- EAI_* → REP -------------------------------------------------------------- */

START_TEST(test_gai_noname){
    ck_assert_int_eq(reply_from_gai(EAI_NONAME), SOCKS_REPLY_HOST_UNREACHABLE);
    // falla definitiva del DNS: como un nombre inexistente (R-08)
    ck_assert_int_eq(reply_from_gai(EAI_FAIL), SOCKS_REPLY_HOST_UNREACHABLE);
}
END_TEST

START_TEST(test_gai_nodata){
    // El nombre existe pero no tiene direcciones: igual que uno inexistente (R-35).
    ck_assert_int_eq(reply_from_gai(EAI_NODATA), SOCKS_REPLY_HOST_UNREACHABLE);
}
END_TEST

START_TEST(test_gai_family){
    ck_assert_int_eq(reply_from_gai(EAI_FAMILY), SOCKS_REPLY_ATYP_NOT_SUPPORTED);
}
END_TEST

/**
 * Falla temporal, memoria, sistema y lo no nombrado → 0x01. -9 es EAI_ADDRFAMILY en glibc,
 * que con _POSIX_C_SOURCE no está definido (R-08).
 */
START_TEST(test_gai_general_failure){
    const int errs[] = { EAI_AGAIN, EAI_MEMORY, EAI_SYSTEM, -9, 0, 999 };
    for(size_t i = 0; i < N(errs); i++){
        ck_assert_msg(reply_from_gai(errs[i]) == SOCKS_REPLY_GENERAL_FAILURE, "EAI %d", errs[i]);
    }
}
END_TEST

START_TEST(test_gai_never_success){
    for(int err = -300; err <= 300; err++){
        const enum socks_reply r = reply_from_gai(err);
        ck_assert_msg(r != SOCKS_REPLY_SUCCEEDED && (unsigned)r < SOCKS_REPLY_COUNT,
                      "EAI %d -> 0x%02X", err, r);
    }
}
END_TEST

/* ---- respuesta: VER REP RSV ATYP BND.ADDR BND.PORT ---------------------------- */

/** sin dirección: 0.0.0.0:0, con cada código REP */
START_TEST(test_marshall_null_bound){
    for(unsigned code = 0; code < SOCKS_REPLY_COUNT; code++){
        uint8_t raw[CAP];
        buffer b;
        buffer_init(&b, sizeof(raw), raw);

        const bool ok = reply_marshall(&b, (enum socks_reply)code, NULL);
        const uint8_t expected[] = { 0x05, (uint8_t)code, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
        ASSERT_LEFTOVER(&b, expected, sizeof(expected));
        ck_assert_msg(ok, "REP 0x%02X", code);
    }
}
END_TEST

/** el puerto 54321 = 0xD431 es asimétrico: distingue el orden de los bytes */
START_TEST(test_marshall_ipv4){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    const struct sockaddr_storage ss = ipv4("192.0.2.10", 54321);

    const bool ok = reply_marshall(&b, SOCKS_REPLY_SUCCEEDED, (const struct sockaddr *)&ss);
    const uint8_t expected[] = { 0x05, 0x00, 0x00, 0x01, 192, 0, 2, 10, 0xD4, 0x31 };
    ASSERT_LEFTOVER(&b, expected, sizeof(expected));
    ck_assert(ok);
}
END_TEST

START_TEST(test_marshall_ipv6){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    const struct sockaddr_storage ss = ipv6("2001:db8::5", 443);

    const bool ok = reply_marshall(&b, SOCKS_REPLY_SUCCEEDED, (const struct sockaddr *)&ss);
    const uint8_t expected[] = {
        0x05, 0x00, 0x00, 0x04,
        0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x05,
        0x01, 0xBB,
    };
    ASSERT_LEFTOVER(&b, expected, sizeof(expected));
    ck_assert(ok);
}
END_TEST

/** ::ffff:192.0.2.10 se informa como IPv4 (decisión 9) */
START_TEST(test_marshall_ipv4_mapped){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    const struct sockaddr_storage ss = ipv6("::ffff:192.0.2.10", 1080);

    const bool ok = reply_marshall(&b, SOCKS_REPLY_SUCCEEDED, (const struct sockaddr *)&ss);
    const uint8_t expected[] = { 0x05, 0x00, 0x00, 0x01, 192, 0, 2, 10, 0x04, 0x38 };
    ASSERT_LEFTOVER(&b, expected, sizeof(expected));
    ck_assert(ok);
}
END_TEST

/** una familia que no es IP se informa como 0.0.0.0:0 */
START_TEST(test_marshall_unknown_family){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct sockaddr_storage ss;
    memset(&ss, 0xEE, sizeof(ss));
    ss.ss_family = AF_UNIX;

    const bool ok = reply_marshall(&b, SOCKS_REPLY_GENERAL_FAILURE, (const struct sockaddr *)&ss);
    const uint8_t expected[] = { 0x05, 0x01, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_LEFTOVER(&b, expected, sizeof(expected));
    ck_assert(ok);
}
END_TEST

/** escribe a continuación de lo que ya hubiera, sin pisarlo */
START_TEST(test_marshall_appends){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    buffer_write(&b, 0xAA);

    const bool ok = reply_marshall(&b, SOCKS_REPLY_CONNECTION_REFUSED, NULL);
    const uint8_t expected[] = { 0xAA, 0x05, 0x05, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    ASSERT_LEFTOVER(&b, expected, sizeof(expected));
    ck_assert(ok);
}
END_TEST

/** con el lugar justo (10 o 22 bytes) se escribe la respuesta completa */
START_TEST(test_marshall_exact_room){
    const struct sockaddr_storage v4 = ipv4("192.0.2.10", 80);
    const struct sockaddr_storage v6 = ipv6("2001:db8::5", 80);
    const struct { const struct sockaddr_storage *sa; size_t len; } cases[] = {
        { NULL, 10 }, { &v4, 10 }, { &v6, 22 },
    };
    for(size_t i = 0; i < N(cases); i++){
        uint8_t raw[22];
        buffer b;
        buffer_init(&b, cases[i].len, raw);

        const bool ok = reply_marshall(&b, SOCKS_REPLY_SUCCEEDED,
                                       (const struct sockaddr *)cases[i].sa);
        size_t avail;
        buffer_read_ptr(&b, &avail);
        ck_assert_msg(avail == cases[i].len, "caso %zu: %zu bytes", i, avail);
        ck_assert_msg(ok, "caso %zu", i);
    }
}
END_TEST

/** sin lugar para la respuesta completa: retorna false y no escribe nada */
START_TEST(test_marshall_no_room){
    const struct sockaddr_storage v4 = ipv4("192.0.2.10", 80);
    const struct sockaddr_storage v6 = ipv6("2001:db8::5", 80);
    const struct { const struct sockaddr_storage *sa; size_t len; } cases[] = {
        { NULL, 10 }, { &v4, 10 }, { &v6, 22 },
    };
    for(size_t i = 0; i < N(cases); i++){
        for(size_t cap = 0; cap < cases[i].len; cap++){
            uint8_t raw[22];
            memset(raw, 0xEE, sizeof(raw));
            buffer b;
            buffer_init(&b, cap, raw);

            const bool ok = reply_marshall(&b, SOCKS_REPLY_SUCCEEDED,
                                           (const struct sockaddr *)cases[i].sa);
            size_t avail;
            buffer_read_ptr(&b, &avail);
            ck_assert_msg(!ok && avail == 0, "caso %zu, lugar %zu", i, cap);
            for(size_t j = 0; j < sizeof(raw); j++){
                ck_assert_msg(raw[j] == 0xEE, "caso %zu, lugar %zu: escribió el byte %zu",
                              i, cap, j);
            }
        }
    }
}
END_TEST

/* ---- suite -------------------------------------------------------------------- */

static Suite *suite(void){
    Suite *s = suite_create("reply");

    TCase *err = tcase_create("errno");
    tcase_add_test(err, test_errno_connection_refused);
    tcase_add_test(err, test_errno_network_unreachable);
    tcase_add_test(err, test_errno_host_unreachable);
    tcase_add_test(err, test_errno_timeout);
    tcase_add_test(err, test_errno_family_not_supported);
    tcase_add_test(err, test_errno_resources);
    tcase_add_test(err, test_errno_unlisted);
    tcase_add_test(err, test_errno_never_success);
    suite_add_tcase(s, err);

    TCase *gai = tcase_create("getaddrinfo");
    tcase_add_test(gai, test_gai_noname);
    tcase_add_test(gai, test_gai_nodata);
    tcase_add_test(gai, test_gai_family);
    tcase_add_test(gai, test_gai_general_failure);
    tcase_add_test(gai, test_gai_never_success);
    suite_add_tcase(s, gai);

    TCase *marshall = tcase_create("respuesta");
    tcase_add_test(marshall, test_marshall_null_bound);
    tcase_add_test(marshall, test_marshall_ipv4);
    tcase_add_test(marshall, test_marshall_ipv6);
    tcase_add_test(marshall, test_marshall_ipv4_mapped);
    tcase_add_test(marshall, test_marshall_unknown_family);
    tcase_add_test(marshall, test_marshall_appends);
    tcase_add_test(marshall, test_marshall_exact_room);
    tcase_add_test(marshall, test_marshall_no_room);
    suite_add_tcase(s, marshall);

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
