/**
 * policy_test.c - pruebas de policy.c. Dueño: Tony.
 */
#include <arpa/inet.h>
#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "policy.h"
#include "tests.h"

/**
 * Pruebas de los destinos prohibidos (decisión 15, policy.h).
 *
 * policy guarda estado: cada prueba fija la administración antes de consultar, así
 * no depende del orden ni de que check ejecute cada prueba en un proceso aparte.
 * En las pruebas que mezclan rechazos y permisos, primero van los rechazos: un stub
 * que permite todo falla en la aserción que mide lo nuevo.
 */

#define MNG_PORT 8080

/* ---- auxiliares --------------------------------------------------------------- */

/** IP literal IPv4 o IPv6 y puerto. Lo que no se usa queda en cero (R-06) */
static struct sockaddr_storage
sa(const char *ip, const uint16_t port) {
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof(ss));
    if(strchr(ip, ':') == NULL) {
        struct sockaddr_in *in = (struct sockaddr_in *)&ss;
        in->sin_family = AF_INET;
        in->sin_port   = htons(port);
        ck_assert_msg(inet_pton(AF_INET, ip, &in->sin_addr) == 1, "IP inválida: %s", ip);
    } else {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;
        in6->sin6_family = AF_INET6;
        in6->sin6_port   = htons(port);
        ck_assert_msg(inet_pton(AF_INET6, ip, &in6->sin6_addr) == 1, "IP inválida: %s", ip);
    }
    return ss;
}

static void
set_mng(const char *ip) {
    const struct sockaddr_storage m = sa(ip, MNG_PORT);
    policy_set_management((const struct sockaddr *)&m);
}

static bool
allows(const char *ip, const uint16_t port) {
    const struct sockaddr_storage d = sa(ip, port);
    return policy_allows((const struct sockaddr *)&d);
}

#define ASSERT_DENIED(ip, port) \
    ck_assert_msg(!allows((ip), (port)), "%s:%u debía rechazarse", (ip), (port))
#define ASSERT_ALLOWED(ip, port) \
    ck_assert_msg(allows((ip), (port)), "%s:%u debía permitirse", (ip), (port))

/* ---- regla 1: misma IP y puerto ----------------------------------------------- */

START_TEST(test_same_ip_and_port_denied) {
    set_mng("127.0.0.1");
    ASSERT_DENIED("127.0.0.1", MNG_PORT);
}
END_TEST

/** la forma mapeada es la misma dirección, en cualquiera de los dos lados */
START_TEST(test_mapped_form_denied) {
    set_mng("127.0.0.1");
    ASSERT_DENIED("::ffff:127.0.0.1", MNG_PORT);
    set_mng("::ffff:127.0.0.1");
    ASSERT_DENIED("127.0.0.1", MNG_PORT);
}
END_TEST

START_TEST(test_ipv6_management_denied) {
    set_mng("::1");
    ASSERT_DENIED("::1", MNG_PORT);
    // una administración solo en ::1 no recibe conexiones a 127.0.0.1
    ASSERT_ALLOWED("127.0.0.1", MNG_PORT);
}
END_TEST

/** otro puerto: se permite. 36895 = 0x901F es 8080 con los bytes invertidos */
START_TEST(test_other_port_allowed) {
    set_mng("127.0.0.1");
    ASSERT_ALLOWED("127.0.0.1", MNG_PORT + 1);
    ASSERT_ALLOWED("127.0.0.1", 80);
    ASSERT_ALLOWED("127.0.0.1", 36895);
}
END_TEST

/** con una administración en una IP concreta, otra IP del mismo puerto no la alcanza */
START_TEST(test_other_ip_allowed) {
    set_mng("127.0.0.1");
    ASSERT_ALLOWED("127.0.0.2", MNG_PORT);
    ASSERT_ALLOWED("192.0.2.1", MNG_PORT);
    ASSERT_ALLOWED("::1", MNG_PORT);
}
END_TEST

/* ---- regla 2: 0.0.0.0 y :: ------------------------------------------------------ */

START_TEST(test_unspecified_denied) {
    set_mng("127.0.0.1");
    ASSERT_DENIED("0.0.0.0", MNG_PORT);
    ASSERT_DENIED("::", MNG_PORT);
    ASSERT_DENIED("::ffff:0.0.0.0", MNG_PORT);
}
END_TEST

START_TEST(test_unspecified_other_port_allowed) {
    set_mng("127.0.0.1");
    ASSERT_ALLOWED("0.0.0.0", 80);
    ASSERT_ALLOWED("::", 80);
}
END_TEST

/* ---- regla 3, limitada a loopback (R-11) ---------------------------------------- */

/** comodín IPv4: acepta todo 127.0.0.0/8, pero no IPv6 */
START_TEST(test_ipv4_wildcard_loopback_denied) {
    set_mng("0.0.0.0");
    ASSERT_DENIED("127.0.0.1", MNG_PORT);
    ASSERT_DENIED("127.0.0.2", MNG_PORT);
    ASSERT_DENIED("127.255.255.254", MNG_PORT);
    ASSERT_DENIED("::ffff:127.1.2.3", MNG_PORT);
    ASSERT_ALLOWED("::1", MNG_PORT);
}
END_TEST

/** comodín IPv6 con IPV6_V6ONLY en 0 (listener.c): acepta también IPv4 */
START_TEST(test_ipv6_wildcard_loopback_denied) {
    set_mng("::");
    ASSERT_DENIED("::1", MNG_PORT);
    ASSERT_DENIED("127.0.0.1", MNG_PORT);
    ASSERT_DENIED("::ffff:127.0.0.1", MNG_PORT);
    ASSERT_DENIED("127.10.0.1", MNG_PORT);
}
END_TEST

START_TEST(test_wildcard_other_port_allowed) {
    set_mng("::");
    ASSERT_ALLOWED("127.0.0.1", 80);
    ASSERT_ALLOWED("::1", 443);
}
END_TEST

/* ---- casos límite --------------------------------------------------------------- */

/** sin administración registrada no hay nada que proteger */
START_TEST(test_no_management_allows) {
    policy_set_management(NULL);
    ASSERT_ALLOWED("127.0.0.1", MNG_PORT);
    ASSERT_ALLOWED("0.0.0.0", MNG_PORT);
}
END_TEST

/** un destino que no es IP se rechaza: connect.c solo consulta direcciones IP */
START_TEST(test_invalid_destination_denied) {
    set_mng("127.0.0.1");
    ck_assert_msg(!policy_allows(NULL), "NULL debía rechazarse");
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof(ss));
    ss.ss_family = AF_UNIX;
    ck_assert_msg(!policy_allows((const struct sockaddr *)&ss), "AF_UNIX debía rechazarse");
}
END_TEST

/** también sin administración registrada (R-12) */
START_TEST(test_invalid_destination_denied_without_management) {
    policy_set_management(NULL);
    ck_assert_msg(!policy_allows(NULL), "NULL debía rechazarse");
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof(ss));
    ss.ss_family = AF_UNIX;
    ck_assert_msg(!policy_allows((const struct sockaddr *)&ss), "AF_UNIX debía rechazarse");
}
END_TEST

/** policy guarda una copia: cambiar después lo que se le pasó no la afecta */
START_TEST(test_management_address_is_copied) {
    struct sockaddr_storage m = sa("127.0.0.1", MNG_PORT);
    policy_set_management((const struct sockaddr *)&m);
    m = sa("192.0.2.9", 9999);
    ASSERT_DENIED("127.0.0.1", MNG_PORT);
}
END_TEST

/* ---- suite -------------------------------------------------------------------- */

static Suite *
suite(void) {
    Suite *s = suite_create("policy");

    TCase *same = tcase_create("misma direccion");
    tcase_add_test(same, test_same_ip_and_port_denied);
    tcase_add_test(same, test_mapped_form_denied);
    tcase_add_test(same, test_ipv6_management_denied);
    tcase_add_test(same, test_other_port_allowed);
    tcase_add_test(same, test_other_ip_allowed);
    suite_add_tcase(s, same);

    TCase *unspec = tcase_create("sin especificar");
    tcase_add_test(unspec, test_unspecified_denied);
    tcase_add_test(unspec, test_unspecified_other_port_allowed);
    suite_add_tcase(s, unspec);

    TCase *wild = tcase_create("comodin");
    tcase_add_test(wild, test_ipv4_wildcard_loopback_denied);
    tcase_add_test(wild, test_ipv6_wildcard_loopback_denied);
    tcase_add_test(wild, test_wildcard_other_port_allowed);
    suite_add_tcase(s, wild);

    TCase *edge = tcase_create("casos limite");
    tcase_add_test(edge, test_no_management_allows);
    tcase_add_test(edge, test_invalid_destination_denied);
    tcase_add_test(edge, test_invalid_destination_denied_without_management);
    tcase_add_test(edge, test_management_address_is_copied);
    suite_add_tcase(s, edge);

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
