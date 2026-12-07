/**
 * access_log_test.c - pruebas de access_log.c y log_buffer.c. Dueño: Mats.
 */
#include <arpa/inet.h>
#include <check.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "access_log.h"
#include "log_buffer.h"
#include "metrics.h"

static char path[] = "/tmp/access_log_testXXXXXX";

static void setup(void){
    metrics_init();
    strcpy(path, "/tmp/access_log_testXXXXXX");
    const int fd = mkstemp(path);
    ck_assert_int_ne(fd, -1);
    close(fd);
    ck_assert(access_log_init(path));
}

static void teardown(void){
    access_log_destroy();
    unlink(path);
}

/** lee el archivo entero en `buf` */
static size_t read_file(char *buf, size_t size){
    FILE *f = fopen(path, "r");
    ck_assert_ptr_nonnull(f);
    const size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
    return n;
}

/** separa una línea por TAB. Retorna la cantidad de columnas */
static int split(char *line, char *cols[], int max){
    int n = 0;
    char *save = NULL;
    for(char *t = strtok_r(line, "\t", &save); t != NULL && n < max;
        t = strtok_r(NULL, "\t", &save)){
        cols[n++] = t;
    }
    return n;
}

static struct sockaddr_in6 mapped_v4(const char *ip4, uint16_t port){
    struct sockaddr_in6 sa = { .sin6_family = AF_INET6, .sin6_port = htons(port) };
    char mapped[64];
    snprintf(mapped, sizeof(mapped), "::ffff:%s", ip4);
    ck_assert_int_eq(inet_pton(AF_INET6, mapped, &sa.sin6_addr), 1);
    return sa;
}

static struct sockaddr_in6 v6(const char *ip, uint16_t port){
    struct sockaddr_in6 sa = { .sin6_family = AF_INET6, .sin6_port = htons(port) };
    ck_assert_int_eq(inet_pton(AF_INET6, ip, &sa.sin6_addr), 1);
    return sa;
}

START_TEST(test_connect_and_close){
    struct sockaddr_in6 client = mapped_v4("200.1.2.3", 53882);
    struct sockaddr_in6 origin = v6("2001:db8::1", 443);
    struct access_info info = {
        .conn_id     = 412,
        .user        = "juan",
        .client      = (struct sockaddr *)&client,
        .fqdn        = "example.org",
        .dst_port    = 443,
        .origin      = (struct sockaddr *)&origin,
        .reply       = SOCKS_REPLY_SUCCEEDED,
    };
    access_log_write(ACCESS_CONNECT, &info);
    info.bytes_c2o   = 517;
    info.bytes_o2c   = 20481;
    info.duration_ms = 15234;
    access_log_write(ACCESS_CLOSE, &info);
    access_log_flush();

    char buf[4096];
    read_file(buf, sizeof(buf));
    char *save = NULL;
    char *first = strtok_r(buf, "\n", &save);
    char *second = strtok_r(NULL, "\n", &save);
    ck_assert_ptr_nonnull(first);
    ck_assert_ptr_nonnull(second);
    ck_assert_ptr_null(strtok_r(NULL, "\n", &save));

    char *c[16];
    ck_assert_int_eq(split(first, c, 16), 11);
    ck_assert_int_eq(strlen(c[0]), 24);
    ck_assert_int_eq(c[0][10], 'T');
    ck_assert_int_eq(c[0][23], 'Z');
    ck_assert_str_eq(c[1], "CONNECT");
    ck_assert_str_eq(c[2], "412");
    ck_assert_str_eq(c[3], "juan");
    ck_assert_str_eq(c[4], "200.1.2.3:53882");   // IPv4 mapeada se muestra como IPv4
    ck_assert_str_eq(c[5], "example.org:443");
    ck_assert_str_eq(c[6], "[2001:db8::1]:443");
    ck_assert_str_eq(c[7], "00");
    ck_assert_str_eq(c[8], "-");
    ck_assert_str_eq(c[9], "-");
    ck_assert_str_eq(c[10], "-");

    ck_assert_int_eq(split(second, c, 16), 11);
    ck_assert_str_eq(c[1], "CLOSE");
    ck_assert_str_eq(c[8], "517");
    ck_assert_str_eq(c[9], "20481");
    ck_assert_str_eq(c[10], "15234");
}
END_TEST

START_TEST(test_auth_fail_and_reject){
    struct sockaddr_in6 client = v6("::1", 40000);
    struct access_info info = {
        .conn_id = 7,
        .user    = "intruso",
        .client  = (struct sockaddr *)&client,
    };
    access_log_write(ACCESS_AUTH_FAIL, &info);

    struct access_info reject = {
        .conn_id = 8,
        .client  = (struct sockaddr *)&client,
        .reply   = SOCKS_REPLY_CONNECTION_REFUSED,
    };
    access_log_write(ACCESS_REJECT, &reject);
    access_log_flush();

    char buf[4096];
    read_file(buf, sizeof(buf));
    char *save = NULL;
    char *first = strtok_r(buf, "\n", &save);
    char *second = strtok_r(NULL, "\n", &save);

    char *c[16];
    ck_assert_int_eq(split(first, c, 16), 11);
    ck_assert_str_eq(c[1], "AUTH_FAIL");
    ck_assert_str_eq(c[3], "intruso");
    ck_assert_str_eq(c[4], "[::1]:40000");
    ck_assert_str_eq(c[5], "-");
    ck_assert_str_eq(c[6], "-");
    ck_assert_str_eq(c[7], "-");

    ck_assert_int_eq(split(second, c, 16), 11);
    ck_assert_str_eq(c[1], "REJECT");
    ck_assert_str_eq(c[3], "-");                 // anónimo
    ck_assert_str_eq(c[7], "05");
}
END_TEST

START_TEST(test_escapes_network_strings){
    struct access_info info = {
        .conn_id = 1,
        .user    = "ju\nan\t\\",
        .fqdn    = "evil.com\n2026-01-01T00:00:00.000Z\tCONNECT",
    };
    access_log_write(ACCESS_REJECT, &info);
    access_log_flush();

    char buf[4096];
    read_file(buf, sizeof(buf));
    // Una sola línea: el salto de línea del nombre no inventó otra.
    ck_assert_ptr_eq(strchr(buf, '\n'), buf + strlen(buf) - 1);

    char *c[16];
    buf[strlen(buf) - 1] = '\0';
    ck_assert_int_eq(split(buf, c, 16), 11);
    ck_assert_str_eq(c[3], "ju\\x0aan\\x09\\x5c");
    ck_assert_str_eq(c[5], "evil.com\\x0a2026-01-01T00:00:00.000Z\\x09CONNECT:0");
}
END_TEST

START_TEST(test_escape_never_splits){
    char dst[6];
    // "a" + "\x0a" no entra entero en 6 bytes con el terminador: se corta antes.
    ck_assert_int_eq(log_buffer_escape(dst, sizeof(dst), "ab\n"), 2);
    ck_assert_str_eq(dst, "ab");
    ck_assert_int_eq(log_buffer_escape(dst, sizeof(dst), NULL), 1);
    ck_assert_str_eq(dst, "-");
}
END_TEST

START_TEST(test_escape_len_keeps_zero_bytes){
    char dst[32];
    ck_assert_int_eq(log_buffer_escape_len(dst, sizeof(dst), "a\0b", 3), 6);
    ck_assert_str_eq(dst, "a\\x00b");
    ck_assert_int_eq(log_buffer_escape_len(dst, sizeof(dst), "\0x", 2), 5);
    ck_assert_str_eq(dst, "\\x00x");
}
END_TEST

/** con user_len el nombre de AUTH_FAIL sale entero aunque tenga ceros (R-29) */
START_TEST(test_user_with_zero_byte){
    struct access_info info = { .conn_id = 1, .user = "ju\0an", .user_len = 5 };
    access_log_write(ACCESS_AUTH_FAIL, &info);
    access_log_flush();

    char buf[4096];
    read_file(buf, sizeof(buf));
    buf[strlen(buf) - 1] = '\0';
    char *c[16];
    ck_assert_int_eq(split(buf, c, 16), 11);
    ck_assert_str_eq(c[3], "ju\\x00an");
}
END_TEST

START_TEST(test_buffer_fills_and_flushes){
    // Más de LOG_BUFFER_SIZE sin volcar: se vuelca solo y no se pierde nada.
    struct access_info info = { .conn_id = 1, .user = "u" };
    const int lines = 20000;
    for(int i = 0; i < lines; i++){
        access_log_write(ACCESS_REJECT, &info);
    }
    access_log_flush();

    FILE *f = fopen(path, "r");
    int count = 0, ch;
    while((ch = fgetc(f)) != EOF){
        count += ch == '\n';
    }
    fclose(f);
    ck_assert_int_eq(count, lines);

    struct metrics_snapshot m;
    metrics_get(&m);
    ck_assert_uint_eq(m.log_lost, 0);
}
END_TEST

START_TEST(test_disk_failure_counts_lost_lines){
    // /dev/full falla toda escritura con ENOSPC.
    struct log_buffer lb;
    ck_assert(log_buffer_open(&lb, "/dev/full", 0644, false));
    log_buffer_append(&lb, "uno\n", 4);
    log_buffer_append(&lb, "dos\n", 4);
    log_buffer_append(&lb, "tres\n", 5);
    log_buffer_flush(&lb);
    log_buffer_close(&lb);

    struct metrics_snapshot m;
    metrics_get(&m);
    ck_assert_uint_eq(m.log_lost, 3);
}
END_TEST

START_TEST(test_appends_to_existing_file){
    struct access_info info = { .conn_id = 1 };
    access_log_write(ACCESS_REJECT, &info);
    access_log_destroy();

    ck_assert(access_log_init(path));
    access_log_write(ACCESS_REJECT, &info);
    access_log_flush();

    char buf[4096];
    read_file(buf, sizeof(buf));
    int count = 0;
    for(char *p = buf; *p != '\0'; p++){
        count += *p == '\n';
    }
    ck_assert_int_eq(count, 2);
}
END_TEST

static Suite *suite(void){
    Suite *s  = suite_create("access_log");
    TCase *tc = tcase_create("access_log");
    tcase_add_checked_fixture(tc, setup, teardown);

    tcase_add_test(tc, test_connect_and_close);
    tcase_add_test(tc, test_auth_fail_and_reject);
    tcase_add_test(tc, test_escapes_network_strings);
    tcase_add_test(tc, test_escape_never_splits);
    tcase_add_test(tc, test_escape_len_keeps_zero_bytes);
    tcase_add_test(tc, test_user_with_zero_byte);
    tcase_add_test(tc, test_buffer_fills_and_flushes);
    tcase_add_test(tc, test_disk_failure_counts_lost_lines);
    tcase_add_test(tc, test_appends_to_existing_file);
    suite_add_tcase(s, tc);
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
