/**
 * mng_cmd_test.c - pruebas de mng_cmd.c. Dueño: Mats.
 */
#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "metrics.h"
#include "mng_cmd.h"
#include "users.h"

static struct mng_cmd_session session;
static struct mng_cmd_out     out;
static enum mng_cmd_result    last;
/** respuesta del último comando, terminada en cero */
static char                   reply[8192];

static void
setup(void) {
    const struct socks5args args = { .disectors_enabled = true };
    config_init(&args, 5056);
    users_init();
    metrics_init();
    mng_cmd_session_init(&session, "admin", "s3cr3t");
    out = (struct mng_cmd_out) { 0 };
}

static void
teardown(void) {
    mng_cmd_out_free(&out);
    users_destroy();
}

/** ejecuta una línea y deja su respuesta en `reply` */
static const char *
run(const char *line) {
    out.len = 0;
    last = mng_cmd_execute(&session, line, strlen(line), &out);
    ck_assert(!out.failed);
    ck_assert_uint_lt(out.len, sizeof(reply));
    memcpy(reply, out.data, out.len);
    reply[out.len] = '\0';
    return reply;
}

static void
login(void) {
    ck_assert_str_eq(run("AUTH admin s3cr3t"), "+OK autenticado\r\n");
}

START_TEST(test_greeting) {
    mng_cmd_greeting(&out);
    ck_assert_uint_eq(out.len, strlen("+OK SOCKS5-ADMIN 1\r\n"));
    ck_assert(memcmp(out.data, "+OK SOCKS5-ADMIN 1\r\n", out.len) == 0);
}
END_TEST

START_TEST(test_auth_ok) {
    login();
    ck_assert_int_eq(last, MNG_CMD_CONTINUE);
    ck_assert_int_eq(session.state, MNG_CMD_TRANSACTION);
    ck_assert_str_eq(run("AUTH admin s3cr3t"), "-ERR BAD_STATE ya autenticado\r\n");
}
END_TEST

START_TEST(test_auth_three_failures_close) {
    ck_assert_str_eq(run("AUTH admin mal"), "-ERR AUTH_FAILED credenciales invalidas\r\n");
    ck_assert_int_eq(last, MNG_CMD_CONTINUE);
    run("AUTH otro s3cr3t");
    ck_assert_int_eq(last, MNG_CMD_CONTINUE);
    ck_assert_str_eq(run("AUTH admin s3cr3"), "-ERR AUTH_FAILED demasiados intentos\r\n");
    ck_assert_int_eq(last, MNG_CMD_CLOSE);
    ck_assert_int_eq(session.state, MNG_CMD_AUTHORIZATION);
}
END_TEST

START_TEST(test_requires_auth) {
    ck_assert_str_eq(run("USERS"), "-ERR AUTH_REQUIRED autenticarse con AUTH\r\n");
    ck_assert_str_eq(run("METRICS"), "-ERR AUTH_REQUIRED autenticarse con AUTH\r\n");
    ck_assert_str_eq(run("ADDUSER a b"), "-ERR AUTH_REQUIRED autenticarse con AUTH\r\n");
    // HELP y QUIT sí se aceptan.
    ck_assert(strncmp(run("HELP"), "+OK comandos\r\n", 14) == 0);
    ck_assert_str_eq(run("QUIT"), "+OK chau\r\n");
    ck_assert_int_eq(last, MNG_CMD_CLOSE);
}
END_TEST

START_TEST(test_syntax_and_unknown) {
    ck_assert_str_eq(run(""), "-ERR SYNTAX linea vacia\r\n");
    ck_assert_str_eq(run("    "), "-ERR SYNTAX linea vacia\r\n");
    ck_assert_str_eq(run("FOO"), "-ERR UNKNOWN_COMMAND comando desconocido\r\n");
    ck_assert(strncmp(run("AUTH admin"), "-ERR SYNTAX ", 12) == 0);
    ck_assert(strncmp(run("AUTH a b c"), "-ERR SYNTAX ", 12) == 0);
    ck_assert_str_eq(run("AUTH admin s3cr3t\x01"), "-ERR SYNTAX caracteres no imprimibles\r\n");
    // Ninguno de estos cuenta como intento fallido.
    ck_assert_uint_eq(session.failures, 0);
}
END_TEST

START_TEST(test_embedded_zero_is_syntax) {
    const char line[] = "AUTH admin s3cr3t\0x";
    out.len = 0;
    mng_cmd_execute(&session, line, sizeof(line) - 1, &out);
    ck_assert(strncmp(out.data, "-ERR SYNTAX", 11) == 0);
    ck_assert_int_eq(session.state, MNG_CMD_AUTHORIZATION);
}
END_TEST

START_TEST(test_case_and_spaces) {
    ck_assert_str_eq(run("  auth   admin  s3cr3t  "), "+OK autenticado\r\n");
    ck_assert(strncmp(run("users"), "+OK 0 usuarios\r\n", 16) == 0);
    // Los argumentos sí distinguen mayúsculas.
    ck_assert_str_eq(run("ADDUSER Juan x"), "+OK usuario agregado\r\n");
    ck_assert_str_eq(run("DELUSER juan"), "-ERR USER_NOT_FOUND el usuario no existe\r\n");
}
END_TEST

START_TEST(test_user_commands) {
    login();
    ck_assert_str_eq(run("ADDUSER juan clave"), "+OK usuario agregado\r\n");
    ck_assert_str_eq(run("ADDUSER juan otra"), "-ERR USER_EXISTS el usuario ya existe\r\n");
    ck_assert_str_eq(run("ADDUSER ju:an x"), "-ERR USER_INVALID nombre o clave invalidos\r\n");
    ck_assert_str_eq(run("ADDUSER ana x"), "+OK usuario agregado\r\n");
    ck_assert_str_eq(run("USERS"), "+OK 2 usuarios\r\njuan\r\nana\r\n.\r\n");

    ck_assert_str_eq(run("PASSWD juan nueva"), "+OK clave cambiada\r\n");
    ck_assert(users_check("juan", 4, "nueva", 5));
    ck_assert_str_eq(run("PASSWD pedro x"), "-ERR USER_NOT_FOUND el usuario no existe\r\n");

    ck_assert_str_eq(run("DELUSER juan"), "+OK usuario borrado\r\n");
    ck_assert_str_eq(run("USERS"), "+OK 1 usuarios\r\nana\r\n.\r\n");
}
END_TEST

START_TEST(test_dot_stuffing) {
    login();
    run("ADDUSER . x");
    run("ADDUSER .hidden x");
    // Un usuario "." no puede terminar la lista.
    ck_assert_str_eq(run("USERS"), "+OK 2 usuarios\r\n..\r\n..hidden\r\n.\r\n");
}
END_TEST

START_TEST(test_metrics) {
    login();
    metrics_conn_opened();
    metrics_bytes(DIR_O2C, 1234);
    metrics_reply(SOCKS_REPLY_CONNECTION_REFUSED);

    const char *r = run("METRICS");
    ck_assert(strncmp(r, "+OK\r\n", 5) == 0);
    ck_assert_ptr_nonnull(strstr(r, "\r\nconns_total 1\r\n"));
    ck_assert_ptr_nonnull(strstr(r, "\r\nconns_current 1\r\n"));
    ck_assert_ptr_nonnull(strstr(r, "\r\nbytes_o2c 1234\r\n"));
    ck_assert_ptr_nonnull(strstr(r, "\r\nreplies_05 1\r\n"));
    ck_assert_ptr_nonnull(strstr(r, "\r\nreplies_08 0\r\n"));
    ck_assert_ptr_nonnull(strstr(r, "\r\nuptime_ms "));
    const size_t len = strlen(r);
    ck_assert_str_eq(r + len - 5, "\r\n.\r\n");
}
END_TEST

START_TEST(test_config_commands) {
    login();
    // Los rangos de cada opción los prueba config_test.c: acá, que el protocolo los traduzca.
    const char *r = run("CONFIG");
    ck_assert(strncmp(r, "+OK\r\n", 5) == 0);
    ck_assert_ptr_nonnull(strstr(r, "\r\nbuffer_size 16384\r\n"));
    ck_assert_ptr_nonnull(strstr(r, "\r\nallow_no_auth false\r\n"));
    ck_assert_str_eq(r + strlen(r) - 5, "\r\n.\r\n");

    ck_assert_str_eq(run("SET idle_timeout_ms 60000"), "+OK\r\n");
    ck_assert_uint_eq(config_get()->idle_timeout_ms, 60000);
    ck_assert_ptr_nonnull(strstr(run("CONFIG"), "\r\nidle_timeout_ms 60000\r\n"));

    ck_assert_str_eq(run("SET allow_no_auth true"), "+OK\r\n");
    ck_assert(config_get()->allow_no_auth);

    ck_assert_str_eq(run("SET buffer_size 12"),
                     "-ERR OUT_OF_RANGE fuera de los limites permitidos\r\n");
    ck_assert_uint_eq(config_get()->buffer_size, 16384);
    ck_assert_str_eq(run("SET allow_no_auth quizas"),
                     "-ERR INVALID_VALUE no se entiende el valor\r\n");
    ck_assert_str_eq(run("SET no_existe_esta_opcion 1"),
                     "-ERR UNKNOWN_OPTION la opcion no existe\r\n");
    ck_assert(strncmp(run("SET buffer_size"), "-ERR SYNTAX ", 12) == 0);
}
END_TEST

START_TEST(test_help_lists_commands) {
    const char *r = run("HELP");
    ck_assert_ptr_nonnull(strstr(r, "\r\nAUTH <usuario> <clave>\r\n"));
    ck_assert_ptr_nonnull(strstr(r, "\r\nQUIT\r\n.\r\n"));
}
END_TEST

START_TEST(test_out_limit) {
    struct mng_cmd_out o = { 0 };
    static char chunk[1024 * 1024];
    for(int i = 0; i < 4; i++) {
        ck_assert(mng_cmd_out_append(&o, chunk, sizeof(chunk)));
    }
    ck_assert(!mng_cmd_out_append(&o, "x", 1));
    ck_assert(o.failed);
    mng_cmd_out_free(&o);
}
END_TEST

START_TEST(test_out_consume) {
    struct mng_cmd_out o = { 0 };
    mng_cmd_out_append(&o, "abcdef", 6);
    mng_cmd_out_consume(&o, 2);
    ck_assert_uint_eq(o.len, 4);
    ck_assert(memcmp(o.data, "cdef", 4) == 0);
    mng_cmd_out_consume(&o, 10);
    ck_assert_uint_eq(o.len, 0);
    mng_cmd_out_free(&o);
}
END_TEST

static Suite *
suite(void) {
    Suite *s  = suite_create("mng_cmd");
    TCase *tc = tcase_create("mng_cmd");
    tcase_add_checked_fixture(tc, setup, teardown);

    tcase_add_test(tc, test_greeting);
    tcase_add_test(tc, test_auth_ok);
    tcase_add_test(tc, test_auth_three_failures_close);
    tcase_add_test(tc, test_requires_auth);
    tcase_add_test(tc, test_syntax_and_unknown);
    tcase_add_test(tc, test_embedded_zero_is_syntax);
    tcase_add_test(tc, test_case_and_spaces);
    tcase_add_test(tc, test_user_commands);
    tcase_add_test(tc, test_dot_stuffing);
    tcase_add_test(tc, test_metrics);
    tcase_add_test(tc, test_config_commands);
    tcase_add_test(tc, test_help_lists_commands);
    tcase_add_test(tc, test_out_limit);
    tcase_add_test(tc, test_out_consume);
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
