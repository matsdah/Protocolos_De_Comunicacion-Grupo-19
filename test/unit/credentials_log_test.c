/**
 * credentials_log_test.c - pruebas de credentials_log.c. Dueño: Mats.
 */
#include <arpa/inet.h>
#include <check.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "credentials_log.h"
#include "metrics.h"

static char path[] = "/tmp/credentials_log_testXXXXXX";

static void
setup(void) {
    metrics_init();
    strcpy(path, "/tmp/credentials_log_testXXXXXX");
    const int fd = mkstemp(path);
    ck_assert_int_ne(fd, -1);
    // Se arranca con permisos amplios: init debe restringirlos.
    fchmod(fd, 0644);
    close(fd);
    ck_assert(credentials_log_init(path));
}

static void
teardown(void) {
    credentials_log_destroy();
    unlink(path);
}

static void
read_file(char *buf, size_t size) {
    FILE *f = fopen(path, "r");
    ck_assert_ptr_nonnull(f);
    const size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
}

static int
split(char *line, char *cols[], int max) {
    int n = 0;
    char *save = NULL;
    for(char *t = strtok_r(line, "\t\n", &save); t != NULL && n < max;
        t = strtok_r(NULL, "\t\n", &save)) {
        cols[n++] = t;
    }
    return n;
}

START_TEST(test_permissions) {
    struct stat st;
    ck_assert_int_eq(stat(path, &st), 0);
    ck_assert_int_eq(st.st_mode & 0777, 0600);
}
END_TEST

START_TEST(test_line_format) {
    struct sockaddr_in client = { .sin_family = AF_INET, .sin_port = htons(5000) };
    struct sockaddr_in origin = { .sin_family = AF_INET, .sin_port = htons(110) };
    inet_pton(AF_INET, "10.0.0.2", &client.sin_addr);
    inet_pton(AF_INET, "192.168.1.10", &origin.sin_addr);

    const struct access_info conn = {
        .conn_id  = 99,
        .user     = "juan",
        .client   = (struct sockaddr *)&client,
        .fqdn     = "pop.example.org",
        .dst_port = 110,
        .origin   = (struct sockaddr *)&origin,
    };
    credentials_log_write(&conn, "POP3", "alice", "s3cr3t", true);
    credentials_log_write(&conn, "POP3", "bob", "mal", false);
    credentials_log_flush();

    char buf[4096];
    read_file(buf, sizeof(buf));
    char *save = NULL;
    char *first = strtok_r(buf, "\n", &save);
    char *second = strtok_r(NULL, "\n", &save);

    char *c[16];
    ck_assert_int_eq(split(first, c, 16), 10);
    ck_assert_str_eq(c[1], "99");
    ck_assert_str_eq(c[2], "juan");
    ck_assert_str_eq(c[3], "10.0.0.2:5000");
    ck_assert_str_eq(c[4], "pop.example.org:110");
    ck_assert_str_eq(c[5], "192.168.1.10:110");
    ck_assert_str_eq(c[6], "POP3");
    ck_assert_str_eq(c[7], "alice");
    ck_assert_str_eq(c[8], "s3cr3t");
    ck_assert_str_eq(c[9], "OK");

    ck_assert_int_eq(split(second, c, 16), 10);
    ck_assert_str_eq(c[7], "bob");
    ck_assert_str_eq(c[9], "ERR");
}
END_TEST

START_TEST(test_escapes_captured_values) {
    const struct access_info conn = { .conn_id = 1 };
    credentials_log_write(&conn, "POP3", "a\tb", "x y\r\n", false);
    credentials_log_flush();

    char buf[4096];
    read_file(buf, sizeof(buf));
    ck_assert_ptr_eq(strchr(buf, '\n'), buf + strlen(buf) - 1);

    char *c[16];
    ck_assert_int_eq(split(buf, c, 16), 10);
    ck_assert_str_eq(c[2], "-");             // sin usuario del proxy
    ck_assert_str_eq(c[7], "a\\x09b");
    ck_assert_str_eq(c[8], "x\\x20y\\x0d\\x0a");
}
END_TEST

static Suite *
suite(void) {
    Suite *s  = suite_create("credentials_log");
    TCase *tc = tcase_create("credentials_log");
    tcase_add_checked_fixture(tc, setup, teardown);

    tcase_add_test(tc, test_permissions);
    tcase_add_test(tc, test_line_format);
    tcase_add_test(tc, test_escapes_captured_values);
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
