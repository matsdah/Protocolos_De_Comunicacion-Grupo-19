/**
 * request_test.c - pruebas de request.c. Dueño: Tony.
 */
#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "request.h"
#include "tests.h"

/**
 * Pruebas del pedido SOCKSv5 (RFC 1928 §4).
 *
 * En cada prueba la primera aserción es la de su objetivo (el contenido del pedido,
 * los bytes sobrantes o el código de error), y el estado va después: así, contra un
 * stub que siempre devuelve PARSE_ERROR, la falla señala lo que la prueba mide.
 *
 * `out` empieza en cero en todas las pruebas salvo la que verifica que init lo
 * limpia: si no, contra una implementación que no lo limpie se leería memoria sin
 * inicializar (R-06).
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

/** arma VER CMD RSV ATYP DST.ADDR DST.PORT. Con FQDN antepone el largo */
static size_t build(uint8_t *dst, const uint8_t cmd, const uint8_t atyp, const uint8_t *addr,
                    const size_t addr_len, const uint16_t port){
    size_t n = 0;
    dst[n++] = 0x05;
    dst[n++] = cmd;
    dst[n++] = 0x00;
    dst[n++] = atyp;
    if(atyp == SOCKS_ATYP_FQDN){
        dst[n++] = (uint8_t)addr_len;
    }
    memcpy(dst + n, addr, addr_len);
    n += addr_len;
    dst[n++] = (uint8_t)(port >> 8);
    dst[n++] = (uint8_t)(port & 0xFF);
    return n;
}

static const uint8_t IP4[4]   = { 127, 0, 0, 1 };
static const uint8_t IP6[16]  = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 };
static const char    NAME[]   = "example.org";
/** datos que el cliente puede mandar pegados al pedido: son del túnel */
static const uint8_t EXTRA[]  = { 'G', 'E', 'T', ' ', '/', '\r', '\n' };

/** parsea `msg` de una vez sobre un pedido nuevo */
static enum parse_status parse_all(const uint8_t *msg, const size_t n, struct request_parser *p,
                                   struct socks_request *out, buffer *b, uint8_t *raw){
    buffer_init(b, CAP, raw);
    request_parser_init(p, out);
    append(b, msg, n);
    return request_parser_consume(p, b);
}

/* ---- pedidos válidos: contenido ----------------------------------------------- */

START_TEST(test_empty_buffer_needs_more){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct socks_request out = { 0 };
    struct request_parser p;
    request_parser_init(&p, &out);

    ck_assert_int_eq(request_parser_consume(&p, &b), PARSE_MORE);
}
END_TEST

START_TEST(test_ipv4){
    uint8_t msg[64], raw[CAP];
    const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV4, IP4, sizeof(IP4), 80);
    buffer b;
    struct socks_request out = { 0 };
    struct request_parser p;
    const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

    ck_assert_int_eq(out.atyp, SOCKS_ATYP_IPV4);
    ck_assert_mem_eq(&out.addr.ipv4, IP4, sizeof(IP4));
    ck_assert_uint_eq(out.port, 80);
    ck_assert_int_eq(out.cmd, SOCKS_CMD_CONNECT);
    ck_assert_int_eq(st, PARSE_DONE);
    ck_assert_uint_eq(pending(&b), 0);
}
END_TEST

START_TEST(test_ipv6){
    uint8_t msg[64], raw[CAP];
    const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV6, IP6, sizeof(IP6), 443);
    buffer b;
    struct socks_request out = { 0 };
    struct request_parser p;
    const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

    ck_assert_int_eq(out.atyp, SOCKS_ATYP_IPV6);
    ck_assert_mem_eq(&out.addr.ipv6, IP6, sizeof(IP6));
    ck_assert_uint_eq(out.port, 443);
    ck_assert_int_eq(st, PARSE_DONE);
    ck_assert_uint_eq(pending(&b), 0);
}
END_TEST

START_TEST(test_fqdn){
    uint8_t msg[300], raw[CAP];
    const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_FQDN,
                           (const uint8_t *)NAME, strlen(NAME), 8080);
    buffer b;
    struct socks_request out = { 0 };
    struct request_parser p;
    const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

    ck_assert_int_eq(out.atyp, SOCKS_ATYP_FQDN);
    ck_assert_str_eq(out.addr.fqdn, NAME);
    ck_assert_uint_eq(out.port, 8080);
    ck_assert_int_eq(st, PARSE_DONE);
    ck_assert_uint_eq(pending(&b), 0);
}
END_TEST

/** FQDN de 255 bytes, el máximo de un byte de largo: pedido de 262 bytes exactos */
START_TEST(test_fqdn_max_len){
    uint8_t name[255], msg[300], raw[CAP];
    memset(name, 'a', sizeof(name));
    size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_FQDN, name, sizeof(name), 80);
    ck_assert_uint_eq(n, 262);
    msg[n++] = 0xAA;  // primer byte del túnel
    buffer b;
    struct socks_request out = { 0 };
    struct request_parser p;
    const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

    ASSERT_LEFTOVER(&b, msg + 262, 1);
    ck_assert_uint_eq(strlen(out.addr.fqdn), 255);
    ck_assert_mem_eq(out.addr.fqdn, name, sizeof(name));
    ck_assert_int_eq(st, PARSE_DONE);
}
END_TEST

/** el contrato solo rechaza el nombre vacío o con un cero: el resto lo decide el DNS */
START_TEST(test_fqdn_any_nonzero_byte){
    const uint8_t name[] = { 'a', ' ', 0x01, '\n', 0x7F, 0x80, 0xFF, '.' };
    uint8_t msg[64], raw[CAP];
    const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_FQDN, name, sizeof(name), 80);
    buffer b;
    struct socks_request out = { 0 };
    struct request_parser p;
    const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

    ck_assert_uint_eq(strlen(out.addr.fqdn), sizeof(name));
    ck_assert_mem_eq(out.addr.fqdn, name, sizeof(name));
    ck_assert_int_eq(st, PARSE_DONE);
}
END_TEST

/** DST.PORT llega en orden de red: un puerto asimétrico distingue el orden */
START_TEST(test_port_byte_order){
    const uint16_t ports[] = { 1, 80, 8080, 0x1234, 0xFF00, 0xFFFF, 0 };
    for(size_t i = 0; i < N(ports); i++){
        uint8_t msg[64], raw[CAP];
        const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV4, IP4, sizeof(IP4), ports[i]);
        buffer b;
        struct socks_request out = { 0 };
        struct request_parser p;
        const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

        ck_assert_msg(out.port == ports[i], "puerto %u, se obtuvo %u", ports[i], out.port);
        ck_assert_int_eq(st, PARSE_DONE);
    }
}
END_TEST

/** CMD distinto de CONNECT no es error de parseo: lo rechaza handshake.c con 0x07 */
START_TEST(test_cmd_not_connect_is_parsed){
    const uint8_t cmds[] = { SOCKS_CMD_BIND, SOCKS_CMD_UDP_ASSOCIATE, 0x00, 0x09, 0xFF };
    for(size_t i = 0; i < N(cmds); i++){
        uint8_t msg[64], raw[CAP];
        const size_t n = build(msg, cmds[i], SOCKS_ATYP_IPV4, IP4, sizeof(IP4), 80);
        buffer b;
        struct socks_request out = { 0 };
        struct request_parser p;
        const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

        ck_assert_msg((unsigned)out.cmd == cmds[i], "CMD 0x%02X", cmds[i]);
        ck_assert_msg(st == PARSE_DONE, "CMD 0x%02X", cmds[i]);
    }
}
END_TEST

/** init no deja datos de un pedido anterior */
START_TEST(test_init_clears_request){
    struct socks_request out = { 0 };
    memset(&out, 0xAB, sizeof(out));
    struct request_parser p;
    request_parser_init(&p, &out);

    struct socks_request zero;
    memset(&zero, 0, sizeof(zero));
    ck_assert_mem_eq(&out, &zero, sizeof(out));
}
END_TEST

/* ---- fragmentación y bytes sobrantes ------------------------------------------ */

/** cada tipo de dirección, partido en dos en cada posición posible */
START_TEST(test_split_at_every_position){
    uint8_t msgs[3][300];
    size_t lens[3];
    lens[0] = build(msgs[0], SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV4, IP4, sizeof(IP4), 80);
    lens[1] = build(msgs[1], SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV6, IP6, sizeof(IP6), 443);
    lens[2] = build(msgs[2], SOCKS_CMD_CONNECT, SOCKS_ATYP_FQDN,
                    (const uint8_t *)NAME, strlen(NAME), 8080);
    const uint16_t ports[] = { 80, 443, 8080 };

    for(size_t m = 0; m < 3; m++){
        for(size_t k = 0; k < lens[m]; k++){
            uint8_t raw[CAP];
            buffer b;
            buffer_init(&b, sizeof(raw), raw);
            struct socks_request out = { 0 };
            struct request_parser p;
            request_parser_init(&p, &out);

            append(&b, msgs[m], k);
            ck_assert_msg(request_parser_consume(&p, &b) == PARSE_MORE,
                          "mensaje %zu, corte en %zu", m, k);
            ck_assert_uint_eq(pending(&b), 0);

            append(&b, msgs[m] + k, lens[m] - k);
            const enum parse_status st = request_parser_consume(&p, &b);
            ck_assert_msg(out.port == ports[m], "mensaje %zu, corte en %zu", m, k);
            ck_assert_msg(st == PARSE_DONE, "mensaje %zu, corte en %zu", m, k);
        }
    }
}
END_TEST

START_TEST(test_one_byte_at_a_time){
    uint8_t msg[300], raw[CAP];
    const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_FQDN,
                           (const uint8_t *)NAME, strlen(NAME), 8080);
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct socks_request out = { 0 };
    struct request_parser p;
    request_parser_init(&p, &out);

    for(size_t i = 0; i < n; i++){
        append(&b, msg + i, 1);
        const enum parse_status expected = i + 1 < n ? PARSE_MORE : PARSE_DONE;
        ck_assert_msg(request_parser_consume(&p, &b) == expected, "byte %zu", i);
    }
    ck_assert_str_eq(out.addr.fqdn, NAME);
    ck_assert_uint_eq(out.port, 8080);
}
END_TEST

/** lo que llega pegado al pedido es del túnel: queda intacto y en orden */
START_TEST(test_leftover_bytes_untouched){
    uint8_t msg[64], raw[CAP];
    size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV4, IP4, sizeof(IP4), 80);
    memcpy(msg + n, EXTRA, sizeof(EXTRA));
    n += sizeof(EXTRA);
    buffer b;
    struct socks_request out = { 0 };
    struct request_parser p;
    const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

    ASSERT_LEFTOVER(&b, EXTRA, sizeof(EXTRA));
    ck_assert_int_eq(st, PARSE_DONE);
}
END_TEST

START_TEST(test_leftover_bytes_split_at_every_position){
    uint8_t stream[300];
    size_t len = build(stream, SOCKS_CMD_CONNECT, SOCKS_ATYP_FQDN,
                       (const uint8_t *)NAME, strlen(NAME), 80);
    memcpy(stream + len, EXTRA, sizeof(EXTRA));
    len += sizeof(EXTRA);

    for(size_t k = 0; k <= len; k++){
        uint8_t raw[CAP];
        buffer b;
        buffer_init(&b, sizeof(raw), raw);
        struct socks_request out = { 0 };
        struct request_parser p;
        request_parser_init(&p, &out);

        append(&b, stream, k);
        request_parser_consume(&p, &b);
        append(&b, stream + k, len - k);
        const enum parse_status st = request_parser_consume(&p, &b);
        size_t avail;
        const uint8_t *rest = buffer_read_ptr(&b, &avail);
        ck_assert_msg(avail == sizeof(EXTRA) && memcmp(rest, EXTRA, avail) == 0,
                      "sobrante incorrecto con corte en %zu", k);
        ck_assert_msg(st == PARSE_DONE, "corte en %zu", k);
    }
}
END_TEST

START_TEST(test_done_is_sticky){
    uint8_t msg[64], raw[CAP];
    size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV4, IP4, sizeof(IP4), 80);
    memcpy(msg + n, EXTRA, sizeof(EXTRA));
    n += sizeof(EXTRA);
    buffer b;
    struct socks_request out = { 0 };
    struct request_parser p;
    const enum parse_status first  = parse_all(msg, n, &p, &out, &b, raw);
    const enum parse_status second = request_parser_consume(&p, &b);

    ck_assert_int_eq(second, PARSE_DONE);
    ASSERT_LEFTOVER(&b, EXTRA, sizeof(EXTRA));
    ck_assert_int_eq(first, PARSE_DONE);
}
END_TEST

/* ---- pedidos inválidos y su código de respuesta ------------------------------- */

START_TEST(test_bad_version){
    const uint8_t versions[] = { 0x00, 0x04, 0x06, 0xFF };
    for(size_t i = 0; i < N(versions); i++){
        uint8_t msg[64], raw[CAP];
        const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV4, IP4, sizeof(IP4), 80);
        msg[0] = versions[i];
        buffer b;
        struct socks_request out = { 0 };
        struct request_parser p;
        const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

        ck_assert_msg(p.error == SOCKS_REPLY_GENERAL_FAILURE, "VER 0x%02X", versions[i]);
        ck_assert_msg(st == PARSE_ERROR, "VER 0x%02X", versions[i]);
    }
}
END_TEST

/** RFC 1928 §4: RSV vale X'00' (R-05) */
START_TEST(test_rsv_not_zero){
    const uint8_t rsvs[] = { 0x01, 0x80, 0xFF };
    for(size_t i = 0; i < N(rsvs); i++){
        uint8_t msg[64], raw[CAP];
        const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV4, IP4, sizeof(IP4), 80);
        msg[2] = rsvs[i];
        buffer b;
        struct socks_request out = { 0 };
        struct request_parser p;
        const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

        ck_assert_msg(p.error == SOCKS_REPLY_GENERAL_FAILURE, "RSV 0x%02X", rsvs[i]);
        ck_assert_msg(st == PARSE_ERROR, "RSV 0x%02X", rsvs[i]);
    }
}
END_TEST

START_TEST(test_unknown_atyp){
    const uint8_t atyps[] = { 0x00, 0x02, 0x05, 0xFF };
    for(size_t i = 0; i < N(atyps); i++){
        uint8_t msg[64], raw[CAP];
        const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV4, IP4, sizeof(IP4), 80);
        msg[3] = atyps[i];
        buffer b;
        struct socks_request out = { 0 };
        struct request_parser p;
        const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

        ck_assert_msg(p.error == SOCKS_REPLY_ATYP_NOT_SUPPORTED, "ATYP 0x%02X: error 0x%02X",
                      atyps[i], p.error);
        ck_assert_msg(st == PARSE_ERROR, "ATYP 0x%02X", atyps[i]);
    }
}
END_TEST

/** el error se detecta aunque el ATYP inválido llegue en otra lectura */
START_TEST(test_unknown_atyp_split){
    uint8_t raw[CAP];
    buffer b;
    buffer_init(&b, sizeof(raw), raw);
    struct socks_request out = { 0 };
    struct request_parser p;
    request_parser_init(&p, &out);

    const uint8_t head[] = { 0x05, 0x01, 0x00 }, atyp = 0x07;
    append(&b, head, sizeof(head));
    const enum parse_status first = request_parser_consume(&p, &b);
    append(&b, &atyp, 1);
    const enum parse_status second = request_parser_consume(&p, &b);

    ck_assert_int_eq(p.error, SOCKS_REPLY_ATYP_NOT_SUPPORTED);
    ck_assert_int_eq(second, PARSE_ERROR);
    ck_assert_int_eq(first, PARSE_MORE);
}
END_TEST

START_TEST(test_fqdn_empty){
    const uint8_t msg[] = { 0x05, 0x01, 0x00, 0x03, 0x00, 0x00, 0x50 };
    uint8_t raw[CAP];
    buffer b;
    struct socks_request out = { 0 };
    struct request_parser p;
    const enum parse_status st = parse_all(msg, sizeof(msg), &p, &out, &b, raw);

    ck_assert_int_eq(p.error, SOCKS_REPLY_GENERAL_FAILURE);
    ck_assert_int_eq(st, PARSE_ERROR);
}
END_TEST

/** un cero al principio, en el medio o al final del nombre */
START_TEST(test_fqdn_with_zero){
    const size_t positions[] = { 0, 3, 10 };
    for(size_t i = 0; i < N(positions); i++){
        uint8_t name[11];
        memcpy(name, NAME, sizeof(name));
        name[positions[i]] = 0x00;
        uint8_t msg[64], raw[CAP];
        const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_FQDN, name, sizeof(name), 80);
        buffer b;
        struct socks_request out = { 0 };
        struct request_parser p;
        const enum parse_status st = parse_all(msg, n, &p, &out, &b, raw);

        ck_assert_msg(p.error == SOCKS_REPLY_GENERAL_FAILURE, "cero en %zu", positions[i]);
        ck_assert_msg(st == PARSE_ERROR, "cero en %zu", positions[i]);
    }
}
END_TEST

START_TEST(test_error_is_sticky){
    uint8_t msg[64], raw[CAP];
    const size_t n = build(msg, SOCKS_CMD_CONNECT, SOCKS_ATYP_IPV4, IP4, sizeof(IP4), 80);
    msg[0] = 0x04;
    buffer b;
    struct socks_request out = { 0 };
    struct request_parser p;
    ck_assert_int_eq(parse_all(msg, n, &p, &out, &b, raw), PARSE_ERROR);
    const size_t before = pending(&b);

    ck_assert_int_eq(request_parser_consume(&p, &b), PARSE_ERROR);
    ck_assert_uint_eq(pending(&b), before);
}
END_TEST

/* ---- suite -------------------------------------------------------------------- */

static Suite *suite(void){
    Suite *s = suite_create("request");

    TCase *valid = tcase_create("pedido valido");
    tcase_add_test(valid, test_empty_buffer_needs_more);
    tcase_add_test(valid, test_ipv4);
    tcase_add_test(valid, test_ipv6);
    tcase_add_test(valid, test_fqdn);
    tcase_add_test(valid, test_fqdn_max_len);
    tcase_add_test(valid, test_fqdn_any_nonzero_byte);
    tcase_add_test(valid, test_port_byte_order);
    tcase_add_test(valid, test_cmd_not_connect_is_parsed);
    tcase_add_test(valid, test_init_clears_request);
    suite_add_tcase(s, valid);

    TCase *frag = tcase_create("fragmentacion");
    tcase_add_test(frag, test_split_at_every_position);
    tcase_add_test(frag, test_one_byte_at_a_time);
    tcase_add_test(frag, test_leftover_bytes_untouched);
    tcase_add_test(frag, test_leftover_bytes_split_at_every_position);
    tcase_add_test(frag, test_done_is_sticky);
    suite_add_tcase(s, frag);

    TCase *invalid = tcase_create("pedido invalido");
    tcase_add_test(invalid, test_bad_version);
    tcase_add_test(invalid, test_rsv_not_zero);
    tcase_add_test(invalid, test_unknown_atyp);
    tcase_add_test(invalid, test_unknown_atyp_split);
    tcase_add_test(invalid, test_fqdn_empty);
    tcase_add_test(invalid, test_fqdn_with_zero);
    tcase_add_test(invalid, test_error_is_sticky);
    suite_add_tcase(s, invalid);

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
