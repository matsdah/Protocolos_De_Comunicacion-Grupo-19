/**
 * fd_limits_test.c - pruebas de fd_limits.c. Dueño: Santi.
 */
#include <check.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "config.h"
#include "fd_limits.h"

struct result {
    unsigned clients;
    rlim_t   soft_after;
};

/** Corre fd_limits_init en un hijo: bajar el límite hard no tiene vuelta atrás. */
static struct result run_with(rlim_t soft, rlim_t hard){
    int p[2];
    ck_assert_int_eq(pipe(p), 0);
    const pid_t pid = fork();
    ck_assert_int_ne(pid, -1);

    if(pid == 0){
        close(p[0]);
        if(freopen("/dev/null", "w", stderr) == NULL){
            _exit(4);
        }
        const struct rlimit rl = { .rlim_cur = soft, .rlim_max = hard };
        if(setrlimit(RLIMIT_NOFILE, &rl) == -1){
            _exit(2);
        }
        struct result r = { .clients = fd_limits_init() };
        struct rlimit after;
        getrlimit(RLIMIT_NOFILE, &after);
        r.soft_after = after.rlim_cur;
        _exit(write(p[1], &r, sizeof(r)) == sizeof(r) ? 0 : 3);
    }

    close(p[1]);
    struct result r = { 0 };
    const ssize_t n = read(p[0], &r, sizeof(r));
    close(p[0]);
    int status;
    waitpid(pid, &status, 0);
    ck_assert_msg(WIFEXITED(status) && WEXITSTATUS(status) == 0 && n == sizeof(r),
                  "el hijo falló (límites %llu/%llu)", (unsigned long long)soft,
                  (unsigned long long)hard);
    return r;
}

static rlim_t current_hard(void){
    struct rlimit rl;
    ck_assert_int_eq(getrlimit(RLIMIT_NOFILE, &rl), 0);
    return rl.rlim_max;
}

#define CLIENTS(limit) (((limit) - CONFIG_FD_RESERVE) / 2)

START_TEST(test_raises_to_target){
    if(current_hard() != RLIM_INFINITY && current_hard() < CONFIG_FD_TARGET){
        return;     // el entorno no lo permite
    }
    const struct result r = run_with(1024, current_hard());
    ck_assert_uint_eq(r.soft_after, CONFIG_FD_TARGET);
    ck_assert_uint_eq(r.clients, CLIENTS(CONFIG_FD_TARGET));
    ck_assert_uint_eq(r.clients, 5056);
}
END_TEST

START_TEST(test_raises_up_to_hard){
    const struct result r = run_with(1024, 4096);
    ck_assert_uint_eq(r.soft_after, 4096);
    ck_assert_uint_eq(r.clients, CLIENTS(4096));
}
END_TEST

START_TEST(test_higher_limit_kept_but_capped){
    const rlim_t hard = current_hard();
    if(hard != RLIM_INFINITY && hard < 2 * CONFIG_FD_TARGET){
        return;
    }
    const struct result r = run_with(2 * CONFIG_FD_TARGET, hard);
    ck_assert_uint_eq(r.soft_after, 2 * CONFIG_FD_TARGET);
    ck_assert_uint_eq(r.clients, CLIENTS(CONFIG_FD_TARGET));
}
END_TEST

START_TEST(test_below_required){
    const struct result r = run_with(1000, 1000);
    ck_assert_uint_eq(r.clients, CLIENTS(1000));
    ck_assert_uint_lt(r.clients, CONFIG_CLIENTS_REQUIRED);
}
END_TEST

START_TEST(test_never_zero){
    const struct result r = run_with(64, 64);
    ck_assert_uint_eq(r.clients, 1);
}
END_TEST

static Suite *suite(void){
    Suite *s  = suite_create("fd_limits");
    TCase *tc = tcase_create("fd_limits");

    tcase_add_test(tc, test_raises_to_target);
    tcase_add_test(tc, test_raises_up_to_hard);
    tcase_add_test(tc, test_higher_limit_kept_but_capped);
    tcase_add_test(tc, test_below_required);
    tcase_add_test(tc, test_never_zero);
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
