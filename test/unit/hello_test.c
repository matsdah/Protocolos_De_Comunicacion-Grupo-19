/**
 * hello_test.c - pruebas de hello.c. Dueño: Tony.
 */
#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "hello.h"
#include "tests.h"

/**
 * Pruebas del saludo SOCKSv5 (RFC 1928 §3) y de la elección de método (decisión 3).
 *
 * La selección se prueba cargando a mano offers_no_auth y offers_userpass, que son
 * campos documentados de hello.h: así cada comportamiento puede fallar solo, sin
 * depender de que el parseo funcione.
 */

#define CAP 512

/* ---- auxiliares --------------------------------------------------------------- */

static void append(buffer *b, const uint8_t *data, const size_t n){
    size_t room;
    uint8_t *ptr = buffer_write_ptr(b, &room);
    ck_assert_uint_ge(room, n);
    memcpy(ptr, data, n);
    buffer_write_adv(b, (ssize_t)n);
}

static size_t pending(buffer *b){
    size_t n;
    buffer_read_ptr(b, &n);
    return n;
}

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

static const uint8_t HELLO_USERPASS[] = { 0x05, 0x01, 0x02 };
static const uint8_t HELLO_THREE[]    = { 0x05, 0x03, 0x00, 0x01, 0x02 };
/** comienzo de un pedido CONNECT: lo que el cliente puede mandar pegado al saludo */
static const uint8_t NEXT_MSG[]       = { 0x05, 0x01, 0x00, 0x01, 0x7F };

/* ---- parseo: mensajes válidos ------------------------------------------------- */

START_TEST(test_empty_buffer_needs_more){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    ck_assert_int_eq(hello_parser_consume(&p, &b), PARSE_MORE);
    ck_assert(!p.offers_no_auth);
    ck_assert(!p.offers_userpass);
}
END_TEST

START_TEST(test_valid_whole_message){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    append(&b, HELLO_USERPASS, sizeof(HELLO_USERPASS));
    ck_assert_int_eq(hello_parser_consume(&p, &b), PARSE_DONE);
    ck_assert_uint_eq(pending(&b), 0);
}
END_TEST

/** el mensaje partido en dos en cada posición posible, incluida la 0 */
START_TEST(test_split_at_every_position){
    const size_t len = sizeof(HELLO_THREE);
    for(size_t k = 0; k < len; k++){
        uint8_t raw[CAP];
        buffer b;
        buffer_init(&b, sizeof(raw), raw);
        struct hello_parser p;
        hello_parser_init(&p);

        append(&b, HELLO_THREE, k);
        ck_assert_msg(hello_parser_consume(&p, &b) == PARSE_MORE, "corte en %zu", k);
        ck_assert_uint_eq(pending(&b), 0);

        append(&b, HELLO_THREE + k, len - k);
        ck_assert_msg(hello_parser_consume(&p, &b) == PARSE_DONE, "corte en %zu", k);
        ck_assert_uint_eq(pending(&b), 0);
    }
}
END_TEST

START_TEST(test_one_byte_at_a_time){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    const size_t len = sizeof(HELLO_THREE);
    for(size_t i = 0; i < len; i++){
        append(&b, HELLO_THREE + i, 1);
        const enum parse_status expected = i + 1 < len ? PARSE_MORE : PARSE_DONE;
        ck_assert_msg(hello_parser_consume(&p, &b) == expected, "byte %zu", i);
    }
}
END_TEST

/** lo que llega pegado al saludo no se consume y queda en el mismo orden */
START_TEST(test_leftover_bytes_untouched){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    append(&b, HELLO_THREE, sizeof(HELLO_THREE));
    append(&b, NEXT_MSG, sizeof(NEXT_MSG));
    const enum parse_status st = hello_parser_consume(&p, &b);
    ASSERT_LEFTOVER(&b, NEXT_MSG, sizeof(NEXT_MSG));
    ck_assert_int_eq(st, PARSE_DONE);
}
END_TEST

/** saludo + mensaje siguiente, partidos en cada posición */
START_TEST(test_leftover_bytes_split_at_every_position){
    uint8_t stream[sizeof(HELLO_THREE) + sizeof(NEXT_MSG)];
    memcpy(stream, HELLO_THREE, sizeof(HELLO_THREE));
    memcpy(stream + sizeof(HELLO_THREE), NEXT_MSG, sizeof(NEXT_MSG));

    for(size_t k = 0; k <= sizeof(stream); k++){
        uint8_t raw[CAP];
        buffer b;
        buffer_init(&b, sizeof(raw), raw);
        struct hello_parser p;
        hello_parser_init(&p);

        append(&b, stream, k);
        hello_parser_consume(&p, &b);
        append(&b, stream + k, sizeof(stream) - k);
        const enum parse_status st = hello_parser_consume(&p, &b);
        size_t avail;
        const uint8_t *rest = buffer_read_ptr(&b, &avail);
        ck_assert_msg(avail == sizeof(NEXT_MSG) && memcmp(rest, NEXT_MSG, avail) == 0,
                      "sobrante incorrecto con corte en %zu", k);
        ck_assert_msg(st == PARSE_DONE, "corte en %zu", k);
    }
}
END_TEST

/** una vez terminado, llamar otra vez no consume el mensaje siguiente */
START_TEST(test_done_is_sticky){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    append(&b, HELLO_USERPASS, sizeof(HELLO_USERPASS));
    append(&b, NEXT_MSG, sizeof(NEXT_MSG));
    const enum parse_status first  = hello_parser_consume(&p, &b);
    const enum parse_status second = hello_parser_consume(&p, &b);
    ck_assert_int_eq(second, PARSE_DONE);
    ASSERT_LEFTOVER(&b, NEXT_MSG, sizeof(NEXT_MSG));
    ck_assert_int_eq(first, PARSE_DONE);
}
END_TEST

/** NMETHODS = 255, el máximo que entra en un byte: consume exactamente 257 bytes */
START_TEST(test_max_methods){
    uint8_t msg[2 + 255 + 1];
    msg[0] = 0x05;
    msg[1] = 255;
    for(size_t i = 0; i < 255; i++){
        msg[2 + i] = (uint8_t)i;  // 0x00..0xFE: incluye 0x00 y 0x02
    }
    msg[2 + 255] = 0xAA;          // primer byte del mensaje siguiente

    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    append(&b, msg, sizeof(msg));
    const enum parse_status st = hello_parser_consume(&p, &b);
    ASSERT_LEFTOVER(&b, msg + 2 + 255, 1);
    ck_assert_int_eq(st, PARSE_DONE);
    ck_assert(p.offers_no_auth);
    ck_assert(p.offers_userpass);
}
END_TEST

/* ---- parseo: qué métodos quedan anotados -------------------------------------- */

static enum parse_status parse_offers(const uint8_t *msg, const size_t n, bool *no_auth,
                                      bool *userpass){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    append(&b, msg, n);
    const enum parse_status st = hello_parser_consume(&p, &b);
    *no_auth  = p.offers_no_auth;
    *userpass = p.offers_userpass;
    return st;
}

START_TEST(test_offers_both_any_order){
    const uint8_t a[] = { 0x05, 0x02, 0x00, 0x02 };
    const uint8_t b[] = { 0x05, 0x02, 0x02, 0x00 };
    bool no_auth, userpass;

    enum parse_status st = parse_offers(a, sizeof(a), &no_auth, &userpass);
    ck_assert(no_auth && userpass);
    ck_assert_int_eq(st, PARSE_DONE);
    st = parse_offers(b, sizeof(b), &no_auth, &userpass);
    ck_assert(no_auth && userpass);
    ck_assert_int_eq(st, PARSE_DONE);
}
END_TEST

START_TEST(test_offers_only_no_auth){
    const uint8_t msg[] = { 0x05, 0x01, 0x00 };
    bool no_auth, userpass;

    const enum parse_status st = parse_offers(msg, sizeof(msg), &no_auth, &userpass);
    ck_assert(no_auth);
    ck_assert(!userpass);
    ck_assert_int_eq(st, PARSE_DONE);
}
END_TEST

/** GSSAPI (0x01), IANA (0x03), privado (0xFE) y 0xFF: válidos pero desconocidos */
START_TEST(test_offers_only_unknown){
    const uint8_t msg[] = { 0x05, 0x04, 0x01, 0x03, 0xFE, 0xFF };
    bool no_auth, userpass;

    const enum parse_status st = parse_offers(msg, sizeof(msg), &no_auth, &userpass);
    ck_assert(!no_auth);
    ck_assert(!userpass);
    ck_assert_int_eq(st, PARSE_DONE);
}
END_TEST

/* ---- parseo: mensajes inválidos ----------------------------------------------- */

START_TEST(test_bad_version){
    const uint8_t versions[] = { 0x00, 0x04, 0x06, 0xFF };
    for(size_t i = 0; i < N(versions); i++){
        uint8_t raw[CAP];
        buffer b;
        buffer_init(&b, sizeof(raw), raw);
        struct hello_parser p;
        hello_parser_init(&p);

        const uint8_t msg[] = { versions[i], 0x01, 0x00 };
        append(&b, msg, sizeof(msg));
        ck_assert_msg(hello_parser_consume(&p, &b) == PARSE_ERROR, "VER 0x%02X", versions[i]);
    }
}
END_TEST

/** sin métodos: saludo completo, sin consumir lo que sigue, y ningún método aceptable (R-03) */
START_TEST(test_zero_methods){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    const uint8_t msg[] = { 0x05, 0x00, 0x05 };
    append(&b, msg, sizeof(msg));
    ck_assert_int_eq(hello_parser_consume(&p, &b), PARSE_DONE);
    ck_assert(buffer_can_read(&b));
    ck_assert_int_eq(hello_select_method(&p, true), SOCKS_METHOD_NO_ACCEPTABLE);
    ck_assert_int_eq(hello_select_method(&p, false), SOCKS_METHOD_NO_ACCEPTABLE);
}
END_TEST

/** igual si NMETHODS llega en una lectura posterior */
START_TEST(test_zero_methods_split){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    const uint8_t ver = 0x05, nmethods = 0x00;
    append(&b, &ver, 1);
    ck_assert_int_eq(hello_parser_consume(&p, &b), PARSE_MORE);
    append(&b, &nmethods, 1);
    ck_assert_int_eq(hello_parser_consume(&p, &b), PARSE_DONE);
    ck_assert_int_eq(hello_select_method(&p, true), SOCKS_METHOD_NO_ACCEPTABLE);
}
END_TEST

/** después de un error se sigue informando error y no se consume nada más */
START_TEST(test_error_is_sticky){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct hello_parser p;
    hello_parser_init(&p);

    const uint8_t msg[] = { 0x04, 0x01, 0x00 };
    append(&b, msg, sizeof(msg));
    ck_assert_int_eq(hello_parser_consume(&p, &b), PARSE_ERROR);
    const size_t before = pending(&b);
    ck_assert_int_eq(hello_parser_consume(&p, &b), PARSE_ERROR);
    ck_assert_uint_eq(pending(&b), before);
}
END_TEST

/* ---- elección de método (decisión 3) ------------------------------------------ */

static enum socks_method select_with(const bool no_auth, const bool userpass,
                                     const bool allow_no_auth){
    struct hello_parser p;
    hello_parser_init(&p);
    p.offers_no_auth  = no_auth;
    p.offers_userpass = userpass;
    return hello_select_method(&p, allow_no_auth);
}

START_TEST(test_select_prefers_userpass){
    ck_assert_int_eq(select_with(true, true, true),  SOCKS_METHOD_USERPASS);
    ck_assert_int_eq(select_with(true, true, false), SOCKS_METHOD_USERPASS);
}
END_TEST

START_TEST(test_select_userpass_only){
    ck_assert_int_eq(select_with(false, true, false), SOCKS_METHOD_USERPASS);
    ck_assert_int_eq(select_with(false, true, true),  SOCKS_METHOD_USERPASS);
}
END_TEST

START_TEST(test_select_no_auth_allowed){
    ck_assert_int_eq(select_with(true, false, true), SOCKS_METHOD_NO_AUTH);
}
END_TEST

START_TEST(test_select_no_auth_not_allowed){
    ck_assert_int_eq(select_with(true, false, false), SOCKS_METHOD_NO_ACCEPTABLE);
}
END_TEST

START_TEST(test_select_nothing_acceptable){
    ck_assert_int_eq(select_with(false, false, true),  SOCKS_METHOD_NO_ACCEPTABLE);
    ck_assert_int_eq(select_with(false, false, false), SOCKS_METHOD_NO_ACCEPTABLE);
}
END_TEST

/* ---- respuesta: VER METHOD ---------------------------------------------------- */

START_TEST(test_marshall_writes_reply){
    const enum socks_method methods[] = {
        SOCKS_METHOD_NO_AUTH, SOCKS_METHOD_USERPASS, SOCKS_METHOD_NO_ACCEPTABLE,
    };
    for(size_t i = 0; i < N(methods); i++){
        uint8_t raw[2];
        buffer b;
        buffer_init(&b, sizeof(raw), raw);

        ck_assert(hello_marshall(&b, methods[i]));
        const uint8_t expected[] = { 0x05, (uint8_t)methods[i] };
        ASSERT_LEFTOVER(&b, expected, sizeof(expected));
    }
}
END_TEST

/** escribe a continuación de lo que ya hubiera, sin pisarlo */
START_TEST(test_marshall_appends){
    uint8_t raw[3];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    const uint8_t prev = 0xAA;
    append(&b, &prev, 1);

    ck_assert(hello_marshall(&b, SOCKS_METHOD_USERPASS));
    const uint8_t expected[] = { 0xAA, 0x05, 0x02 };
    ASSERT_LEFTOVER(&b, expected, sizeof(expected));
}
END_TEST

/** sin lugar para los dos bytes: retorna false y no escribe nada */
START_TEST(test_marshall_no_room){
    for(size_t cap = 0; cap < 2; cap++){
        uint8_t raw[2] = { 0xEE, 0xEE };
        buffer b;
        buffer_init(&b, cap, raw);

        ck_assert(!hello_marshall(&b, SOCKS_METHOD_USERPASS));
        ck_assert_uint_eq(pending(&b), 0);
        ck_assert_uint_eq(raw[0], 0xEE);
        ck_assert_uint_eq(raw[1], 0xEE);
    }
}
END_TEST

/* ---- suite -------------------------------------------------------------------- */

static Suite *suite(void){
    Suite *s = suite_create("hello");

    TCase *valid = tcase_create("parseo valido");
    tcase_add_test(valid, test_empty_buffer_needs_more);
    tcase_add_test(valid, test_valid_whole_message);
    tcase_add_test(valid, test_split_at_every_position);
    tcase_add_test(valid, test_one_byte_at_a_time);
    tcase_add_test(valid, test_leftover_bytes_untouched);
    tcase_add_test(valid, test_leftover_bytes_split_at_every_position);
    tcase_add_test(valid, test_done_is_sticky);
    tcase_add_test(valid, test_max_methods);
    suite_add_tcase(s, valid);

    TCase *offers = tcase_create("metodos ofrecidos");
    tcase_add_test(offers, test_offers_both_any_order);
    tcase_add_test(offers, test_offers_only_no_auth);
    tcase_add_test(offers, test_offers_only_unknown);
    suite_add_tcase(s, offers);

    TCase *invalid = tcase_create("parseo invalido");
    tcase_add_test(invalid, test_bad_version);
    tcase_add_test(invalid, test_zero_methods);
    tcase_add_test(invalid, test_zero_methods_split);
    tcase_add_test(invalid, test_error_is_sticky);
    suite_add_tcase(s, invalid);

    TCase *select = tcase_create("eleccion");
    tcase_add_test(select, test_select_prefers_userpass);
    tcase_add_test(select, test_select_userpass_only);
    tcase_add_test(select, test_select_no_auth_allowed);
    tcase_add_test(select, test_select_no_auth_not_allowed);
    tcase_add_test(select, test_select_nothing_acceptable);
    suite_add_tcase(s, select);

    TCase *marshall = tcase_create("respuesta");
    tcase_add_test(marshall, test_marshall_writes_reply);
    tcase_add_test(marshall, test_marshall_appends);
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
