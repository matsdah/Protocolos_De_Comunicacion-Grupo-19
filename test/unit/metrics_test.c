/**
 * metrics_test.c - pruebas de metrics.c. Dueño: Mats.
 */
#include <check.h>
#include <stdlib.h>
#include <time.h>

#include "metrics.h"

static void
setup(void) {
    metrics_init();
}

static struct metrics_snapshot
snapshot(void) {
    struct metrics_snapshot m;
    metrics_get(&m);
    return m;
}

START_TEST(test_starts_at_zero) {
    const struct metrics_snapshot m = snapshot();
    ck_assert_uint_eq(m.conns_total, 0);
    ck_assert_uint_eq(m.conns_current, 0);
    ck_assert_uint_eq(m.conns_peak, 0);
    ck_assert_uint_eq(m.tunnels_total, 0);
    ck_assert_uint_eq(m.bytes[DIR_C2O], 0);
    ck_assert_uint_eq(m.replies[SOCKS_REPLY_SUCCEEDED], 0);
}
END_TEST

START_TEST(test_connections_and_peak) {
    metrics_conn_opened();
    metrics_conn_opened();
    metrics_conn_opened();
    metrics_conn_closed();
    metrics_conn_closed();
    metrics_conn_opened();

    const struct metrics_snapshot m = snapshot();
    ck_assert_uint_eq(m.conns_total, 4);
    ck_assert_uint_eq(m.conns_current, 2);
    ck_assert_uint_eq(m.conns_peak, 3);
}
END_TEST

START_TEST(test_never_negative) {
    metrics_conn_closed();
    metrics_tunnel_closed();
    const struct metrics_snapshot m = snapshot();
    ck_assert_uint_eq(m.conns_current, 0);
    ck_assert_uint_eq(m.tunnels_current, 0);
}
END_TEST

START_TEST(test_tunnels_and_bytes) {
    metrics_tunnel_opened();
    metrics_tunnel_opened();
    metrics_tunnel_closed();
    metrics_bytes(DIR_C2O, 100);
    metrics_bytes(DIR_O2C, 5000);
    metrics_bytes(DIR_O2C, 1);
    metrics_bytes((enum direction)7, 99);   // fuera de rango: se ignora

    const struct metrics_snapshot m = snapshot();
    ck_assert_uint_eq(m.tunnels_total, 2);
    ck_assert_uint_eq(m.tunnels_current, 1);
    ck_assert_uint_eq(m.bytes[DIR_C2O], 100);
    ck_assert_uint_eq(m.bytes[DIR_O2C], 5001);
}
END_TEST

START_TEST(test_replies_auth_and_log) {
    metrics_reply(SOCKS_REPLY_SUCCEEDED);
    metrics_reply(SOCKS_REPLY_CONNECTION_REFUSED);
    metrics_reply(SOCKS_REPLY_CONNECTION_REFUSED);
    metrics_reply((enum socks_reply)0x42);  // fuera de rango: se ignora
    metrics_auth_failed();
    metrics_log_lost(3);
    metrics_log_lost(2);

    const struct metrics_snapshot m = snapshot();
    ck_assert_uint_eq(m.replies[SOCKS_REPLY_SUCCEEDED], 1);
    ck_assert_uint_eq(m.replies[SOCKS_REPLY_CONNECTION_REFUSED], 2);
    ck_assert_uint_eq(m.auth_failed, 1);
    ck_assert_uint_eq(m.log_lost, 5);
}
END_TEST

START_TEST(test_uptime_advances) {
    const uint64_t before = snapshot().uptime_ms;
    nanosleep(&(struct timespec) { .tv_nsec = 20 * 1000 * 1000 }, NULL);
    ck_assert_uint_ge(snapshot().uptime_ms, before + 15);
}
END_TEST

START_TEST(test_init_resets) {
    metrics_conn_opened();
    metrics_init();
    ck_assert_uint_eq(snapshot().conns_total, 0);
}
END_TEST

static Suite *
suite(void) {
    Suite *s  = suite_create("metrics");
    TCase *tc = tcase_create("metrics");
    tcase_add_checked_fixture(tc, setup, NULL);

    tcase_add_test(tc, test_starts_at_zero);
    tcase_add_test(tc, test_connections_and_peak);
    tcase_add_test(tc, test_never_negative);
    tcase_add_test(tc, test_tunnels_and_bytes);
    tcase_add_test(tc, test_replies_auth_and_log);
    tcase_add_test(tc, test_uptime_advances);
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
