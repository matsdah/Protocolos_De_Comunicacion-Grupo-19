/**
 * config_test.c - pruebas de config.c. Dueño: Santi.
 */
#include <check.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"

#define CEILING 600

static void
setup(void) {
    const struct socks5args args = { .disectors_enabled = true };
    config_init(&args, CEILING);
}

/* ---- config_foreach ---------------------------------------------------------- */

#define SEEN_MAX 32

struct seen {
    size_t n;
    char   name[SEEN_MAX][64];
    char   value[SEEN_MAX][64];
};

static void
collect(const char *name, const char *value, void *ctx) {
    struct seen *s = ctx;
    ck_assert_uint_lt(s->n, SEEN_MAX);
    snprintf(s->name[s->n], sizeof(s->name[s->n]), "%s", name);
    snprintf(s->value[s->n], sizeof(s->value[s->n]), "%s", value);
    s->n++;
}

/** valor que muestra CONFIG para `name`, o NULL si no aparece */
static const char *
shown(const char *name) {
    static struct seen s;
    memset(&s, 0, sizeof(s));
    config_foreach(collect, &s);
    for(size_t i = 0; i < s.n; i++) {
        if(strcmp(s.name[i], name) == 0) {
            return s.value[i];
        }
    }
    return NULL;
}

START_TEST(test_defaults) {
    const struct config *c = config_get();
    ck_assert_uint_eq(c->handshake_timeout_ms, 10000);
    ck_assert_uint_eq(c->buffer_size, 16 * 1024);
    ck_assert_uint_eq(c->max_clients, CEILING);
    ck_assert(!c->allow_no_auth);
    ck_assert(c->dissectors_enabled);
}
END_TEST

START_TEST(test_foreach_lists_every_option) {
    struct seen s = { 0 };
    config_foreach(collect, &s);

    const char *expected[] = {
        "handshake_timeout_ms", "dns_timeout_ms", "connect_attempt_timeout_ms",
        "connect_total_timeout_ms", "idle_timeout_ms", "buffer_size", "max_clients",
        "allow_no_auth", "dissectors_enabled",
    };
    const size_t n = sizeof(expected) / sizeof(expected[0]);
    ck_assert_uint_eq(s.n, n);
    for(size_t i = 0; i < n; i++) {
        ck_assert_str_eq(s.name[i], expected[i]);
    }
}
END_TEST

START_TEST(test_foreach_formats_values) {
    ck_assert_str_eq(shown("handshake_timeout_ms"), "10000");
    ck_assert_str_eq(shown("buffer_size"), "16384");
    ck_assert_str_eq(shown("max_clients"), "600");
    ck_assert_str_eq(shown("allow_no_auth"), "false");
    ck_assert_str_eq(shown("dissectors_enabled"), "true");
}
END_TEST

/* ---- config_set: casos válidos --------------------------------------------- */

START_TEST(test_set_number) {
    ck_assert_int_eq(config_set("idle_timeout_ms", "60000"), CONFIG_OK);
    ck_assert_uint_eq(config_get()->idle_timeout_ms, 60000);
    ck_assert_str_eq(shown("idle_timeout_ms"), "60000");
}
END_TEST

START_TEST(test_set_size) {
    ck_assert_int_eq(config_set("buffer_size", "4096"), CONFIG_OK);
    ck_assert_uint_eq(config_get()->buffer_size, 4096);
}
END_TEST

START_TEST(test_set_bool) {
    ck_assert_int_eq(config_set("allow_no_auth", "true"), CONFIG_OK);
    ck_assert(config_get()->allow_no_auth);
    ck_assert_int_eq(config_set("allow_no_auth", "FALSE"), CONFIG_OK);
    ck_assert(!config_get()->allow_no_auth);
}
END_TEST

START_TEST(test_set_limits_are_inclusive) {
    ck_assert_int_eq(config_set("buffer_size", "1024"), CONFIG_OK);
    ck_assert_int_eq(config_set("buffer_size", "1048576"), CONFIG_OK);
    ck_assert_int_eq(config_set("handshake_timeout_ms", "1000"), CONFIG_OK);
    ck_assert_int_eq(config_set("max_clients", "1"), CONFIG_OK);
    ck_assert_int_eq(config_set("max_clients", "600"), CONFIG_OK);
}
END_TEST

START_TEST(test_set_leading_zeros) {
    ck_assert_int_eq(config_set("buffer_size", "004096"), CONFIG_OK);
    ck_assert_uint_eq(config_get()->buffer_size, 4096);
}
END_TEST

/* ---- config_set: errores, que no cambian nada ------------------------------- */

START_TEST(test_set_unknown) {
    ck_assert_int_eq(config_set("color", "azul"), CONFIG_UNKNOWN);
    ck_assert_int_eq(config_set("", "1"), CONFIG_UNKNOWN);
    ck_assert_int_eq(config_set(NULL, "1"), CONFIG_UNKNOWN);
    // Los nombres distinguen mayúsculas: son identificadores, como en CONFIG.
    ck_assert_int_eq(config_set("BUFFER_SIZE", "4096"), CONFIG_UNKNOWN);
}
END_TEST

START_TEST(test_set_invalid_number) {
    const char *bad[] = {
        "", "abc", "-1", "+5", " 5000", "5000 ", "5000ms", "0x1000", "1e4", "12.5",
    };
    for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        ck_assert_msg(config_set("idle_timeout_ms", bad[i]) == CONFIG_INVALID,
                      "\"%s\" debería ser inválido", bad[i]);
    }
    ck_assert_int_eq(config_set("idle_timeout_ms", NULL), CONFIG_INVALID);
    ck_assert_uint_eq(config_get()->idle_timeout_ms, 300000);
}
END_TEST

START_TEST(test_set_invalid_bool) {
    const char *bad[] = { "", "1", "0", "yes", "truee", " true" };
    for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        ck_assert_msg(config_set("allow_no_auth", bad[i]) == CONFIG_INVALID,
                      "\"%s\" debería ser inválido", bad[i]);
    }
    ck_assert(!config_get()->allow_no_auth);
}
END_TEST

START_TEST(test_set_out_of_range) {
    ck_assert_int_eq(config_set("buffer_size", "12"), CONFIG_OUT_OF_RANGE);
    ck_assert_int_eq(config_set("buffer_size", "1023"), CONFIG_OUT_OF_RANGE);
    ck_assert_int_eq(config_set("buffer_size", "1048577"), CONFIG_OUT_OF_RANGE);
    ck_assert_int_eq(config_set("handshake_timeout_ms", "999"), CONFIG_OUT_OF_RANGE);
    ck_assert_int_eq(config_set("handshake_timeout_ms", "0"), CONFIG_OUT_OF_RANGE);
    ck_assert_uint_eq(config_get()->buffer_size, 16 * 1024);
    ck_assert_uint_eq(config_get()->handshake_timeout_ms, 10000);
}
END_TEST

START_TEST(test_set_overflow_is_out_of_range) {
    // Ni unsigned long long lo representa: se entiende el número, pero no se puede usar.
    ck_assert_int_eq(config_set("idle_timeout_ms", "99999999999999999999999"),
                     CONFIG_OUT_OF_RANGE);
    // Entra en unsigned long long pero no en unsigned: no debe truncarse.
    ck_assert_int_eq(config_set("idle_timeout_ms", "4294968296"), CONFIG_OUT_OF_RANGE);
    ck_assert_uint_eq(config_get()->idle_timeout_ms, 300000);
}
END_TEST

START_TEST(test_max_clients_bounded_by_ceiling) {
    ck_assert_int_eq(config_set("max_clients", "601"), CONFIG_OUT_OF_RANGE);
    ck_assert_int_eq(config_set("max_clients", "0"), CONFIG_OUT_OF_RANGE);
    ck_assert_uint_eq(config_get()->max_clients, CEILING);
}
END_TEST

START_TEST(test_init_resets) {
    ck_assert_int_eq(config_set("buffer_size", "4096"), CONFIG_OK);
    const struct socks5args args = { .disectors_enabled = false };
    config_init(&args, 100);
    ck_assert_uint_eq(config_get()->buffer_size, 16 * 1024);
    ck_assert_uint_eq(config_get()->max_clients, 100);
    ck_assert(!config_get()->dissectors_enabled);
    // El tope nuevo se aplica a SET.
    ck_assert_int_eq(config_set("max_clients", "101"), CONFIG_OUT_OF_RANGE);
}
END_TEST

static Suite *
suite(void) {
    Suite *s  = suite_create("config");
    TCase *tc = tcase_create("config");
    tcase_add_checked_fixture(tc, setup, NULL);

    tcase_add_test(tc, test_defaults);
    tcase_add_test(tc, test_foreach_lists_every_option);
    tcase_add_test(tc, test_foreach_formats_values);
    tcase_add_test(tc, test_set_number);
    tcase_add_test(tc, test_set_size);
    tcase_add_test(tc, test_set_bool);
    tcase_add_test(tc, test_set_limits_are_inclusive);
    tcase_add_test(tc, test_set_leading_zeros);
    tcase_add_test(tc, test_set_unknown);
    tcase_add_test(tc, test_set_invalid_number);
    tcase_add_test(tc, test_set_invalid_bool);
    tcase_add_test(tc, test_set_out_of_range);
    tcase_add_test(tc, test_set_overflow_is_out_of_range);
    tcase_add_test(tc, test_max_clients_bounded_by_ceiling);
    tcase_add_test(tc, test_init_resets);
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
