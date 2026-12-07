/**
 * auth_test.c - pruebas de auth.c. Dueño: Tony.
 */
#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "auth.h"
#include "tests.h"

/**
 * Pruebas de la subnegociación usuario/contraseña (RFC 1929 §2): parseo y respuesta.
 * auth.c no valida credenciales (lo hace handshake.c con users.h).
 */

#define CAP 1024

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

/** como macro, para que check informe la línea de la prueba */
#define ASSERT_LEFTOVER(b, expected, n) do {                    \
        size_t avail_;                                          \
        const uint8_t *ptr_ = buffer_read_ptr((b), &avail_);    \
        ck_assert_uint_eq(avail_, (n));                         \
        ck_assert_mem_eq(ptr_, (expected), (n));                \
    } while(0)

/** arma VER ULEN UNAME PLEN PASSWD en `out`; retorna el largo */
static size_t auth_msg(uint8_t *out, const uint8_t *user, uint8_t ulen, const uint8_t *pass,
                       uint8_t plen){
    size_t n = 0;
    out[n++] = 0x01;
    out[n++] = ulen;
    memcpy(out + n, user, ulen);
    n += ulen;
    out[n++] = plen;
    memcpy(out + n, pass, plen);
    n += plen;
    return n;
}

/** 01 | 04 "juan" | 06 "s3cr3t" */
static const uint8_t JUAN[] = {
    0x01, 0x04, 'j', 'u', 'a', 'n', 0x06, 's', '3', 'c', 'r', '3', 't',
};
/** comienzo de un pedido CONNECT: lo que el cliente puede mandar pegado */
static const uint8_t NEXT_MSG[] = { 0x05, 0x01, 0x00, 0x01, 0x7F };

#define ASSERT_JUAN(p) do {                                     \
        ck_assert_uint_eq((p)->ulen, 4);                        \
        ck_assert_uint_eq((p)->plen, 6);                        \
        ck_assert_mem_eq((p)->username, "juan", 5);             \
        ck_assert_mem_eq((p)->password, "s3cr3t", 7);           \
    } while(0)

/* ---- parseo: mensajes válidos ------------------------------------------------- */

START_TEST(test_empty_buffer_needs_more){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_MORE);
}
END_TEST

/** mensaje completo: nombre y contraseña con su largo y terminados en cero */
START_TEST(test_valid_whole_message){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    append(&b, JUAN, sizeof(JUAN));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_DONE);
    ASSERT_JUAN(&p);
    ck_assert_uint_eq(pending(&b), 0);
}
END_TEST

/** el mensaje partido en dos en cada posición posible: mismo resultado */
START_TEST(test_split_at_every_position){
    for(size_t cut = 0; cut <= sizeof(JUAN); cut++){
        uint8_t raw[CAP];
        buffer b;
        buffer_init(&b, sizeof(raw), raw);
        struct auth_parser p;
        auth_parser_init(&p);

        append(&b, JUAN, cut);
        const enum parse_status first = auth_parser_consume(&p, &b);
        ck_assert_int_eq(first, cut == sizeof(JUAN) ? PARSE_DONE : PARSE_MORE);
        ck_assert_uint_eq(pending(&b), 0);
        append(&b, JUAN + cut, sizeof(JUAN) - cut);
        ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_DONE);
        ASSERT_JUAN(&p);
    }
}
END_TEST

/** de a un byte: PARSE_MORE hasta el último */
START_TEST(test_byte_by_byte){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    for(size_t i = 0; i < sizeof(JUAN); i++){
        append(&b, JUAN + i, 1);
        const enum parse_status st = auth_parser_consume(&p, &b);
        ck_assert_int_eq(st, i + 1 == sizeof(JUAN) ? PARSE_DONE : PARSE_MORE);
    }
    ASSERT_JUAN(&p);
}
END_TEST

/** lo que llega pegado (el pedido) queda en el buffer para el estado siguiente */
START_TEST(test_leaves_next_message){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    append(&b, JUAN, sizeof(JUAN));
    append(&b, NEXT_MSG, sizeof(NEXT_MSG));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_DONE);
    ASSERT_LEFTOVER(&b, NEXT_MSG, sizeof(NEXT_MSG));
    ASSERT_JUAN(&p);
}
END_TEST

/** largos extremos: 1 y 255 bytes */
START_TEST(test_length_limits){
    uint8_t user[255], pass[255];
    memset(user, 'u', sizeof(user));
    memset(pass, 'p', sizeof(pass));
    const uint8_t lens[][2] = { { 1, 1 }, { 255, 255 }, { 1, 255 }, { 255, 1 } };
    for(size_t k = 0; k < N(lens); k++){
        uint8_t raw[CAP], msg[CAP];
        buffer b;
        buffer_init(&b, sizeof(raw), raw);
        struct auth_parser p;
        auth_parser_init(&p);
        const size_t n = auth_msg(msg, user, lens[k][0], pass, lens[k][1]);

        append(&b, msg, n);
        ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_DONE);
        ck_assert_uint_eq(p.ulen, lens[k][0]);
        ck_assert_uint_eq(p.plen, lens[k][1]);
        ck_assert_mem_eq(p.username, user, lens[k][0]);
        ck_assert_mem_eq(p.password, pass, lens[k][1]);
        ck_assert_int_eq(p.username[lens[k][0]], '\0');
        ck_assert_int_eq(p.password[lens[k][1]], '\0');
        ck_assert_uint_eq(pending(&b), 0);
    }
}
END_TEST

/**
 * RFC 1929 permite cualquier byte, incluido el cero: se copia con su largo. Comparar como
 * texto haría pasar "ad\0min" por "ad" (users.h). Los octetos 0x80 y 0xFF prueban que la
 * conversión a char no pierde el bit alto.
 */
START_TEST(test_zero_bytes_are_kept){
    static const uint8_t user[] = { 'a', 'd', 0x00, 'm', 'i', 'n', 0x80, 0xFF };
    static const uint8_t pass[] = { 0x00, 'x', 0xFF, 0x80 };
    uint8_t raw[CAP], msg[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    append(&b, msg, auth_msg(msg, user, sizeof(user), pass, sizeof(pass)));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_DONE);
    ck_assert_uint_eq(p.ulen, sizeof(user));
    ck_assert_uint_eq(p.plen, sizeof(pass));
    ck_assert_mem_eq(p.username, user, sizeof(user));
    ck_assert_mem_eq(p.password, pass, sizeof(pass));
}
END_TEST

/* ---- parseo: mensajes inválidos ----------------------------------------------- */

/** VER distinto de 0x01 (por ejemplo, 0x05, la versión de SOCKS): error en el primer byte */
START_TEST(test_bad_version){
    static const uint8_t msg[] = { 0x05, 0x04, 'j', 'u', 'a', 'n' };
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    append(&b, msg, sizeof(msg));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_ERROR);
    ASSERT_LEFTOVER(&b, msg + 1, sizeof(msg) - 1);
}
END_TEST

/** ULEN en cero: error (auth.h; RFC 1929: de 1 a 255 bytes) */
START_TEST(test_empty_username){
    static const uint8_t msg[] = { 0x01, 0x00, 0x01, 'x' };
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    append(&b, msg, sizeof(msg));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_ERROR);
    ASSERT_LEFTOVER(&b, msg + 2, sizeof(msg) - 2);
}
END_TEST

/** PLEN en cero: error */
START_TEST(test_empty_password){
    static const uint8_t msg[] = { 0x01, 0x01, 'u', 0x00, 'x' };
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    append(&b, msg, sizeof(msg));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_ERROR);
    ASSERT_LEFTOVER(&b, msg + 4, sizeof(msg) - 4);
}
END_TEST

/* ---- estados finales ---------------------------------------------------------- */

/** terminado, no consume más aunque lleguen bytes */
START_TEST(test_done_is_final){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    append(&b, JUAN, sizeof(JUAN));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_DONE);
    append(&b, NEXT_MSG, sizeof(NEXT_MSG));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_DONE);
    ASSERT_LEFTOVER(&b, NEXT_MSG, sizeof(NEXT_MSG));
    ASSERT_JUAN(&p);
}
END_TEST

/** con error, tampoco */
START_TEST(test_error_is_final){
    static const uint8_t bad[] = { 0x02 };
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct auth_parser p;
    auth_parser_init(&p);

    append(&b, bad, sizeof(bad));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_ERROR);
    append(&b, JUAN, sizeof(JUAN));
    ck_assert_int_eq(auth_parser_consume(&p, &b), PARSE_ERROR);
    ASSERT_LEFTOVER(&b, JUAN, sizeof(JUAN));
}
END_TEST

/* ---- respuesta ---------------------------------------------------------------- */

/** VER 0x01 y STATUS: 0x00 éxito, 0x01 falla (RFC 1929: distinto de cero) */
START_TEST(test_marshall){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);

    ck_assert(auth_marshall(&b, true));
    ck_assert(auth_marshall(&b, false));
    static const uint8_t expected[] = { 0x01, 0x00, 0x01, 0x01 };
    ASSERT_LEFTOVER(&b, expected, sizeof(expected));
}
END_TEST

/**
 * Sin lugar para los 2 bytes: false y no escribe nada, ni siquiera en el único byte libre
 * (un centinela lo verifica: avanzar el índice no es la única forma de escribir). Con 2
 * exactos, entra.
 */
START_TEST(test_marshall_needs_room){
    uint8_t raw[3] = { 0, 0, 0xCC };
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    buffer_write(&b, 0xAA);
    buffer_write(&b, 0xBB);

    ck_assert(!auth_marshall(&b, true));
    ck_assert_uint_eq(raw[2], 0xCC);
    static const uint8_t before[] = { 0xAA, 0xBB };
    ASSERT_LEFTOVER(&b, before, sizeof(before));

    buffer_reset(&b);
    buffer_write(&b, 0xAA);
    ck_assert(auth_marshall(&b, false));
    static const uint8_t after[] = { 0xAA, 0x01, 0x01 };
    ASSERT_LEFTOVER(&b, after, sizeof(after));
}
END_TEST

/* ---- suite -------------------------------------------------------------------- */

static Suite *suite(void){
    Suite *s = suite_create("auth");

    TCase *ok = tcase_create("válidos");
    tcase_add_test(ok, test_empty_buffer_needs_more);
    tcase_add_test(ok, test_valid_whole_message);
    tcase_add_test(ok, test_split_at_every_position);
    tcase_add_test(ok, test_byte_by_byte);
    tcase_add_test(ok, test_leaves_next_message);
    tcase_add_test(ok, test_length_limits);
    tcase_add_test(ok, test_zero_bytes_are_kept);
    suite_add_tcase(s, ok);

    TCase *bad = tcase_create("inválidos");
    tcase_add_test(bad, test_bad_version);
    tcase_add_test(bad, test_empty_username);
    tcase_add_test(bad, test_empty_password);
    suite_add_tcase(s, bad);

    TCase *fin = tcase_create("estados finales");
    tcase_add_test(fin, test_done_is_final);
    tcase_add_test(fin, test_error_is_final);
    suite_add_tcase(s, fin);

    TCase *out = tcase_create("respuesta");
    tcase_add_test(out, test_marshall);
    tcase_add_test(out, test_marshall_needs_room);
    suite_add_tcase(s, out);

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
